#!/usr/bin/env python3
"""Separate NoWD policy bundle + binding gate; delegate actual input FD exec."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import sys
import types

HERE = Path(__file__).resolve().parent
ABI = 'emucap-private-watchdog-before-fxo-v1'
POLICY = 'excluded-from-birth-v1'
PIN = '2d103407f8715a4feff64012bd2d195878965822'
EXECUTORS = {profile:('private-input-profile-exec.py','bbafac2ed547e6a715379898f823ac79c93fb103971878a00d772b77121e747f') for profile in ('digital-v1','digital-nousb-v1')}

MANIFEST = 'watchdog-exec-manifest.json'

def digest(raw):
    return hashlib.sha256(raw).hexdigest()

def executor(profile):
    if profile not in EXECUTORS:
        raise ValueError('unsupported input profile; watchdog policy is independent')
    name, expected = EXECUTORS[profile]
    path = HERE / name
    raw = path.read_bytes()
    if digest(raw) != expected:
        raise ValueError('actual private input FD executor source drift')
    module = types.ModuleType('watchdog_actual_input_executor')
    module.__file__ = str(path)
    exec(compile(raw, str(path), 'exec'), module.__dict__)
    return module

def directory(module, generation):
    root, fd = module._directory(generation)
    sdk_work = Path('/home/helena/dev/helworks-emu/emucap/adapters/rpcs3/work')
    protected = (sdk_work, HERE.parent)
    if any(root == p or root.is_relative_to(p) or p.is_relative_to(root) for p in protected):
        os.close(fd)
        raise ValueError('generation must be disjoint from SDK/cache/frozen prototype')
    return root, fd

def policy_bytes(root):
    return (ABI + '\n' + POLICY + '\n' + PIN + '\n' + str(root) + '\n').encode()

def read(module, path):
    path = Path(path).absolute()
    _, fd = module._directory(path.parent)
    try:
        return module._read_at(fd, path.name)
    finally:
        os.close(fd)

def write_at(fd, name, raw):
    output = os.open(name, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o400, dir_fd=fd)
    with os.fdopen(output, 'wb') as stream:
        stream.write(raw)

def prepare(argv, generation, profile='digital-v1'):
    module = executor(profile)
    root, fd = directory(module, generation)
    try:
        # The actual input preparer validates generated static config and owns
        # its independent manifest. No capability is asserted by either bundle.
        staged = module.prepare(argv, root) if profile == 'digital-v1' else module.prepare(argv, root, profile)
        raw = policy_bytes(root)
        write_at(fd, 'watchdog-policy.bundle', raw)
        manifest = {'schema': 1, 'generation': str(root), 'policy': POLICY,
                    'private_watchdog_runtime_abi': ABI, 'policy_sha256': digest(raw),
                    'input_profile': profile, 'input_bundle': str(staged['bundle']),
                    'input_executor_sha256': EXECUTORS[profile][1],
                    'capture_wired': False, 'admission_supported': False}
        write_at(fd, MANIFEST, (json.dumps(manifest, sort_keys=True, indent=2) + '\n').encode())
        return {'bundle': str(root), 'input_bundle': str(staged['bundle']),
                'environment': {**staged['environment'], 'EMUCAP_GENERATION_HOME': str(root),
                                'EMUCAP_RPCS3_PRIVATE_WATCHDOG': POLICY}}
    finally:
        os.close(fd)

def verify(bundle):
    # Both supported executors share the reviewed bounded no-follow reader.
    reader = executor('digital-v1')
    root, fd = directory(reader, bundle)
    try:
        manifest = json.loads(reader._read_at(fd, MANIFEST), object_pairs_hook=reader._unique)
        keys = {'schema', 'generation', 'policy', 'private_watchdog_runtime_abi', 'policy_sha256',
                'input_profile', 'input_bundle', 'input_executor_sha256', 'capture_wired', 'admission_supported'}
        if (set(manifest) != keys or manifest['schema'] != 1 or manifest['generation'] != str(root) or
            manifest['policy'] != POLICY or manifest['private_watchdog_runtime_abi'] != ABI or
            manifest['capture_wired'] is not False or manifest['admission_supported'] is not False):
            raise ValueError('divergent watchdog preparation manifest')
        profile = manifest['input_profile']
        module = executor(profile)
        if manifest['input_executor_sha256'] != EXECUTORS[profile][1]:
            raise ValueError('input executor provenance mismatch')
        policy = reader._read_at(fd, 'watchdog-policy.bundle')
        if policy != policy_bytes(root) or manifest['policy_sha256'] != digest(policy):
            raise ValueError('watchdog policy ABI/pin/generation mismatch')
        native = module.verify(manifest['input_bundle'])
        if native['generation'] != str(root) or native['profile'] != profile:
            raise ValueError('input and watchdog generations/profiles differ')
        return manifest, module
    finally:
        os.close(fd)

def validate_binding(module, binding, expected_binding_sha, expected_binary_sha):
    raw = read(module, binding)
    proof = json.loads(raw, object_pairs_hook=module._unique)
    if (not expected_binding_sha or digest(raw) != expected_binding_sha or not expected_binary_sha or
        proof.get('schema') != 1 or proof.get('compiled_private_watchdog') is not True or
        proof.get('private_watchdog_runtime_abi') != ABI or proof.get('sdk_only') is not False or
        proof.get('admission_supported') is not False or proof.get('binary_sha256') != expected_binary_sha):
        raise ValueError('missing/divergent compiled NoWD binding/ABI/BINsha')
    for field in ('private_watchdog_abi_symbol_sha256', 'compiler_input_manifest_sha256'):
        value = proof.get(field)
        if not isinstance(value, str) or len(value) != 64 or any(c not in '0123456789abcdef' for c in value):
            raise ValueError('missing NoWD compiler/symbol provenance')
    return proof

def execute(bundle, executable, expected_sha, binding, binding_sha, input_binding=None, input_binding_sha=None):
    manifest, module = verify(bundle)
    validate_binding(module, binding, binding_sha, expected_sha)
    # A separate input binding is permitted only for the SAME binary. The real
    # input executor checks its own ABI/capability, hashes the open executable,
    # and execs that FD. No subprocess, path-based exec, or admission fallback.
    input_binding = binding if input_binding is None else input_binding
    input_binding_sha = binding_sha if input_binding_sha is None else input_binding_sha
    environment = {'EMUCAP_GENERATION_HOME': manifest['generation'], 'EMUCAP_RPCS3_PRIVATE_WATCHDOG': POLICY}
    old = {key: os.environ.get(key) for key in environment}
    try:
        os.environ.update(environment)
        module.execute(manifest['input_bundle'], executable, expected_sha, input_binding, input_binding_sha)
        raise RuntimeError('Native FD exec unexpectedly returned')
    finally:
        for key, value in old.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value

if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] not in ('prepare', 'verify'):
        staged = prepare(sys.argv[1:], os.environ['EMUCAP_GENERATION_HOME'],
                         os.environ.get('EMUCAP_RPCS3_PRIVATE_INPUT_MODE', 'digital-v1'))
        execute(staged['bundle'], os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_NATIVE_EXE'],
                os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_NATIVE_SHA256'],
                os.environ['EMUCAP_RPCS3_PRIVATE_WATCHDOG_BINDING'],
                os.environ['EMUCAP_RPCS3_PRIVATE_WATCHDOG_BINDING_SHA256'],
                os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_BINDING'],
                os.environ['EMUCAP_RPCS3_PRIVATE_INPUT_BINDING_SHA256'])
    parser = argparse.ArgumentParser()
    parser.add_argument('mode', choices=('prepare', 'verify'))
    parser.add_argument('generation', type=Path)
    parser.add_argument('--input-profile', choices=tuple(EXECUTORS), default='digital-v1')
    parser.add_argument('native_argv', nargs=argparse.REMAINDER)
    args = parser.parse_args()
    result = prepare(args.native_argv[1:] if args.native_argv[:1] == ['--'] else args.native_argv,
                     args.generation, args.input_profile) if args.mode == 'prepare' else verify(args.generation)[0]
    print(json.dumps(result, indent=2))
