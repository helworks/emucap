"""Explicit NoWD build routing. Importing this module never builds or runs Native."""
from pathlib import Path
import hashlib
import json
import shutil
import subprocess

HERE = Path(__file__).resolve().parent
FROZEN = HERE / 'private_watchdog_input'
ABI = 'emucap-private-watchdog-before-fxo-v1'
SYMBOL = 'emucap_private_watchdog_abi_v1'
SYSTEM = 'rpcs3/Emu/System.cpp'
TARGETS = (SYSTEM, 'rpcs3/Emu/Cell/lv2/sys_game.cpp', 'rpcs3/Emu/Cell/lv2/lv2.cpp')
SOURCES = ('private_watchdog.cpp', 'native_watchdog_profile.cpp', 'native_profile.cpp')
REQUIRED = {'--private-input', '--static-profile', '--own-fields', '--hle-vblank', '--rsx-turns', '--fxo-lifetime'}
SYSTEM_SHA = 'fc4811472eb12f796f0b66239106f691d5df842c539e70b9c6cec1d5a0912f27'
HOOKS = ('#include "Emu/emucap/emucap_rpcs3.h"',
         'if (autostart && !emucap_rpcs3_start_frozen_requested())', '\temucap_rpcs3_stop();')

def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def validate_options(argv):
    enabled = '--private-watchdog' in argv
    syntax = '--private-watchdog-sdk' in argv
    if syntax and not enabled:
        raise ValueError('watchdog SDK requires --private-watchdog')
    if enabled:
        missing = REQUIRED - set(argv)
        if missing:
            raise ValueError('NoWD requires existing static/input birth pipeline: ' + ','.join(sorted(missing)))
        if '--link' in argv and syntax:
            raise ValueError('SDK syntax cannot link Native')
        if '--link' in argv and not any(x in argv for x in ('--private-input-evidence', '--raw-spu-evidence')):
            raise ValueError('NoWD link requires explicit compiler evidence')
        if any(x in argv for x in ('--identity-sdk', '--lifecycle-sdk', '--private-input-sdk', '--raw-spu-sdk', '--sysio-sdk')):
            raise ValueError('select one SDK projection; NoWD uses --private-watchdog-sdk')
    return enabled, syntax

def verify_inputs():
    expected = json.loads((HERE / 'private-watchdog-inputs.json').read_text())['inputs_sha256']
    for relative, digest in expected.items():
        if sha(HERE / relative) != digest:
            raise ValueError('frozen optin input drift: ' + relative)

def seed_system(sdk, overlay):
    """Preserve earlier layers; never reseed an existing overlay."""
    original = Path(sdk) / SYSTEM
    if sha(original) != SYSTEM_SHA:
        raise ValueError('working System baseline drift')
    destination = Path(overlay) / SYSTEM
    if not destination.exists():
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(original, destination)
    require_system_hooks(destination)

def require_system_hooks(path):
    text = Path(path).read_text()
    if any(text.count(hook) != 1 for hook in HOOKS):
        raise ValueError('working System host bridge hooks missing/ambiguous')

def stage_headers(headers):
    verify_inputs()
    for source in FROZEN.iterdir():
        if source.suffix in ('.h', '.inc'):
            shutil.copyfile(source, Path(headers) / source.name)
    # Defining C++ and its quote headers share ONE physical header identity.
    for name in SOURCES:
        shutil.copyfile(FROZEN / name, Path(headers) / name)

def apply(sdk, overlay):
    thread = (Path(overlay) / 'Utilities/Thread.h').read_text()
    for namespace in ('spu_compiler_idle', 'debug_workers_idle'):
        friend = 'friend struct emucap_rpcs3::' + namespace + '::NativeAccess;'
        if thread.count(friend) != 2:
            raise ValueError('NoWD requires the two existing const Thread probes: ' + namespace)
    subprocess.run(['python3', str(FROZEN / 'apply-private-watchdog-hooks.py'), str(sdk), str(overlay)], check=True)
    require_system_hooks(Path(overlay) / SYSTEM)
    return json.loads((Path(overlay) / 'private-watchdog-manifest.json').read_text())

def route_pairs(pairs, overlay, headers):
    selected=[]
    for source,suffix in pairs:
        source=Path(source)
        if source.name=='native_profile.cpp':
            source=Path(headers)/source.name
        elif '#include "native_profile.h"' in source.read_text() and (source.parent/'native_profile.h').is_file():
            # Quote-local lookup otherwise sees the legacy Resolved layout
            # beside the adapter CPP, ahead of every -iquote/-I override.
            target=Path(headers)/source.name
            if source.resolve()!=target.resolve():shutil.copyfile(source,target)
            source=target
        selected.append((source,suffix))
    pairs=selected
    pairs += [(Path(headers) / name, '/emucap/emucap_rpcs3.cpp') for name in SOURCES[:2]]
    pairs += [(Path(overlay) / relative, '/' + relative) for relative in TARGETS]
    return pairs

def uses_selected_profile(source, headers):
    source=Path(source)
    return '#include "native_profile.h"' in source.read_text() and (
        source.parent==Path(headers) or not (source.parent/'native_profile.h').exists())

def header_origin(name):
    source = FROZEN / name
    return source if source.is_file() else None

def require_symbol(rows):
    matches = [row.split() for row in rows.splitlines() if row.split() and row.split()[-1] == SYMBOL]
    if len(matches) != 1 or len(matches[0]) < 3 or matches[0][-2] != 'T':
        raise ValueError('NoWD requires one exact strong ABI definition')
    return ' '.join(matches[0]) + '\n'

def object_symbol(records, nm):
    selected = [r for r in records if Path(r['source']).name == 'private_watchdog.cpp']
    if len(selected) != 1:
        raise ValueError('NoWD defining object absent/duplicate')
    record = selected[0]
    if sha(record['object']) != record['object_sha256']:
        raise ValueError('NoWD defining object changed')
    return require_symbol(subprocess.check_output([nm, '--defined-only', record['object']], text=True))

def linked_symbol(binary, nm):
    text = require_symbol(subprocess.check_output([nm, '--defined-only', str(binary)], text=True))
    if ABI.encode() not in Path(binary).read_bytes():
        raise ValueError('NoWD executable ABI marker missing')
    return text

def source_inputs():
    return [HERE/'check-native.py',Path(__file__),HERE/'private-watchdog-inputs.json',
        HERE/'private-watchdog-profile-exec.py',HERE/'private-input-profile-exec.py',
        *(p for p in sorted(FROZEN.iterdir()) if p.is_file())]

def binding_fields(receipt, symbol_path):
    if receipt.get('sdk_only') is not False or not receipt.get('binary_sha256'):
        raise ValueError('NoWD binding requires actual linked executable')
    return {'compiled_private_watchdog': True, 'private_watchdog_runtime_abi': ABI,
            'private_watchdog_abi_symbol_sha256': sha(symbol_path)}
