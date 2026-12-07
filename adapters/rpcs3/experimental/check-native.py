"""Compile the isolated native scheduler with cached RPCS3 flags; never invoke Ninja."""
from pathlib import Path
import json
import shlex
import subprocess
import tempfile
import importlib.util
import shutil
import ast
import sys
import hashlib

def native_vfs_plan(argv):
    enabled='--native-vfs' in argv
    sdk='--native-vfs-sdk' in argv
    if sdk and not enabled:raise ValueError('VFS SDK requires explicit --native-vfs')
    if enabled:
        required={'--native-mcp','--static-profile','--fxo-lifetime','--private-input',
                  '--rsx-turns','--cold-controller','--private-nousb'}
        missing=required-set(argv)
        if missing:raise ValueError('VFS requires actual guarded private Native profile: '+','.join(sorted(missing)))
    return {'enabled':enabled,'sdk_only':sdk,'runtime_profile':'sealed-readonly-direct-v1',
            'bootstrap_abi':'native-loader-main-hle-queue21-v1' if enabled else None,
            'bootstrap_abi_literal':'EMUCAP_RPCS3_VFS_BOOTSTRAP_ABI:native-loader-main-hle-queue21-v1' if enabled else None,
            'native_guest_proven':False,'checkpoint_replay':False,'full_state':False}
native_vfs_selection=native_vfs_plan(sys.argv[1:])
native_vfs=native_vfs_selection['enabled']
native_vfs_sdk=native_vfs_selection['sdk_only']
from spu_vertical_builder import validate_options as validate_spu_vertical
import spu_vertical_builder
native_spu_vertical,native_spu_vertical_sdk=validate_spu_vertical(sys.argv[1:])

def spu_cached_compile_command(metadata):
    command=metadata.get('native_spu_compile_command')
    if not isinstance(command,list) or not command or any(not isinstance(x,str) for x in command):return None
    return list(command)


native_mcp = '--native-mcp' in sys.argv
cold_controller = '--cold-controller' in sys.argv
class_collection = '--class-collection' in sys.argv
if class_collection:
    required={'--native-mcp','--private-nousb','--private-watchdog','--raw-spu-lease','--sysio-continuation'}
    if required-set(sys.argv):raise ValueError('class collection requires both actual private class providers and retained Raw/SysIO')
if '--assembled-mcp-sdk' in sys.argv and not native_mcp:
    raise ValueError('assembled MCP SDK requires explicit native-mcp selection')
if cold_controller and not native_mcp:
    raise ValueError('cold-controller requires explicit native-mcp selection')
if native_mcp:
    required={'--cold-controller','--private-input','--fxo-lifetime','--rsx-turns'}
    if required-set(sys.argv):raise ValueError('MCP requires its actual cold/input/FXO/RSX selection')
    if '--private-nousb-preflight' in sys.argv:raise ValueError('NoUSB-only preflight does not bind the optional MCP source selection')

private_watchdog = '--private-watchdog' in sys.argv
watchdog_sdk = '--private-watchdog-sdk' in sys.argv
if watchdog_sdk and not private_watchdog:
    raise ValueError('watchdog SDK requires its actual opt-in')
if private_watchdog:
    from watchdog_builder import validate_options, verify_inputs
    import watchdog_builder as watchdog
    validate_options(sys.argv)
    verify_inputs()

NOUSB_ABI='emucap-private-input-before-backup-nousb-v1'
NOUSB_DEFAULT_ABI='emucap-private-input-before-backup-v1'
NOUSB_REQUIRED=['--private-input','--static-profile','--own-fields','--hle-vblank','--rsx-turns','--fxo-lifetime']
NOUSB_NATIVE_UNITS=['rpcs3/Emu/System.cpp','rpcs3/Emu/Cell/lv2/sys_usbd.cpp',
    'rpcs3/Emu/Cell/lv2/lv2.cpp','rpcs3/Emu/Cell/Modules/cellUsbd.cpp','rpcs3/Emu/Cell/Modules/cellUsbpspcm.cpp']
NOUSB_FILES=['native_input_profile.h','native_input_profile.cpp','private_input_config_v1.h',
    'private_input_config_v1.cpp','private_nousb.h','private_nousb.cpp','private_nousb_state.h',
    'native_nousb_profile.h','native_nousb_profile.cpp']
def private_nousb_plan(argv,artifact_root):
    # This runs BEFORE SDK reads, evidence/cache mkdir, recipes or compilers.
    disabled={'enabled':False,'runtime_abi':NOUSB_DEFAULT_ABI,'files':{},'recipes':[],
        'native_units':[],'required_flags':[],'native_build_or_run':False}
    if '--private-nousb' not in argv:return disabled
    missing=[flag for flag in NOUSB_REQUIRED if flag not in argv]
    if missing:raise ValueError('NoUSB requires explicit existing profile flags: '+','.join(missing))
    if '--link' in argv and any(flag in argv for flag in ('--identity-sdk','--lifecycle-sdk','--private-input-sdk','--raw-spu-sdk','--sysio-sdk')):
        raise ValueError('NoUSB SDK-only selection cannot link')
    evidence_flags=[flag for flag in ('--private-input-evidence','--raw-spu-evidence') if flag in argv]
    if len(evidence_flags)>1:raise ValueError('NoUSB requires one explicit provenance directory')
    for flag in evidence_flags:
        index=argv.index(flag)+1
        if index>=len(argv) or argv[index].startswith('--'):raise ValueError('NoUSB provenance directory missing')
    if '--link' in argv and not any(flag in argv for flag in ('--private-input-evidence','--raw-spu-evidence')):
        raise ValueError('NoUSB link requires an explicit compiler provenance directory')
    if any(flag in argv for flag in ('--fixture','--timer-proof','--vblank-proof','--timer-fixture')):
        raise ValueError('NoUSB builder is compile/binding only; a reviewed explicit-mode driver is required')
    artifact_root=Path(artifact_root)
    experimental=artifact_root/'emucap/adapters/rpcs3/experimental'
    files={}
    for name in NOUSB_FILES:
        path=experimental/('private_nousb_input' if name in {'native_input_profile.h','native_input_profile.cpp'} else '')/name
        if not path.is_file():raise ValueError('NoUSB Main source missing: '+name)
        files[name]={'path':str(path),'sha256':hashlib.sha256(path.read_bytes()).hexdigest()}
    guest=experimental/'apply-private-nousb-guest-hooks.py'
    birth=experimental/'apply-private-nousb-birth-hooks.py'
    inputs=[Path(record['path']) for record in files.values()]+[birth,guest,experimental/'private_nousb_native.inc',experimental/'private-input-profile-exec.py']
    if any(not p.is_file() for p in inputs):raise ValueError('NoUSB Main source closure incomplete')
    return {'enabled':True,'runtime_abi':NOUSB_ABI,'files':files,'required_flags':NOUSB_REQUIRED,
        'recipes':[str(birth),str(guest)],'native_units':NOUSB_NATIVE_UNITS,
        'guest_recipe_sha256':hashlib.sha256(guest.read_bytes()).hexdigest(),
        'birth_freeze_sha256':'428bd747062241cc63a3066adb7695f5d26f05bd683986a17ad735630fa5ef10',
        'system_seed_sha256':'fc4811472eb12f796f0b66239106f691d5df842c539e70b9c6cec1d5a0912f27',
        'source_inputs':[str(p) for p in inputs],
        'native_build_or_run':False,'runtime_mode_requires_explicit_wrapper':'digital-nousb-v1','admission_supported':False}

def stage_private_nousb(plan,headers):
    if not plan['enabled']:return {}
    prepared={}
    for name,record in plan['files'].items():
        raw=Path(record['path']).read_bytes()
        if hashlib.sha256(raw).hexdigest()!=record['sha256']:raise ValueError('NoUSB source changed before staging: '+name)
        prepared[name]=raw
    headers.mkdir(parents=True,exist_ok=True)
    for name,raw in prepared.items():(headers/name).write_bytes(raw)
    return {name:headers/name for name in prepared}
def private_nousb_source(plan,adapter,name):
    return Path(plan['files'][name]['path']) if plan['enabled'] and name in plan['files'] else adapter/'experimental'/name
def private_nousb_alias(plan,adapter,name):
    if plan['enabled'] and name in plan['files']:return Path(plan['files'][name]['path'])
    return adapter/('experimental' if name.startswith('native_') or name in
        {'raw_spu_lease.h','sysio_continuation.h','sysio_publication.h','private_nousb.h',
         'cold_controller.h','cold_state.h','cold_ack.h','cold_storage.h',
         'parked_pause.h','mcp_replay_ingress.h','private_thread_writer_fence.h','class_collection.h','class_policy_context.h'} else 'host')/name
def seed_private_nousb_system(plan,native_sdk,overlay):
    if not plan['enabled']:return
    relative=Path('rpcs3/Emu/System.cpp');target=overlay/relative
    if target.exists():return # NEVER replace earlier baseline/native/Root hooks.
    raw=(native_sdk/relative).read_bytes()
    if hashlib.sha256(raw).hexdigest()!=plan['system_seed_sha256']:raise ValueError('NoUSB working System seed changed')
    target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(raw)
def private_nousb_binding(plan,binding):
    result=dict(binding)
    if not plan['enabled']:return result
    if (result.get('private_input') is not True or result.get('sdk_only') is not False or
        result.get('admission_supported') is not False or result.get('runtime_abi')!=plan['runtime_abi']):
        raise ValueError('NoUSB compiled binding requires its private-input ABI and false admission')
    result['private_nousb']=True
    result['private_nousb_birth_freeze_sha256']=plan['birth_freeze_sha256']
    result['private_nousb_guest_recipe_sha256']=plan['guest_recipe_sha256']
    return result
def require_private_nousb_abi(plan,symbols):
    if not plan['enabled']:return
    for name in ('emucap_private_input_abi_v1','emucap_private_nousb_abi_v1'):
        rows=[r.split() for r in symbols.splitlines() if len(r.split())>=3 and r.split()[-1]==name]
        if len(rows)!=1 or rows[0][-2]!='T':raise ValueError('NoUSB ABI needs exactly one strong T: '+name)
def require_private_nousb_units(plan,records,effective):
    if not plan['enabled']:return
    expected=[Path(p).name for p in plan['native_units']]+[n for n in plan['files'] if n.endswith('.cpp')]
    for name in expected:
        rows=[r for r in records if Path(r['source']).name==name]
        if (len(rows)!=1 or name not in effective or not rows[0].get('object_sha256') or
            rows[0]['source_sha256']!=hashlib.sha256(effective[name].read_bytes()).hexdigest()):
            raise ValueError('NoUSB defining TU missing/duplicate or effective body changed: '+name)
nousb_plan = private_nousb_plan(sys.argv[1:],Path(__file__).resolve().parents[4])
private_nousb = nousb_plan['enabled']
if '--private-nousb-preflight' in sys.argv:
    print(json.dumps(nousb_plan,sort_keys=True));raise SystemExit(0)
root = Path(__file__).resolve().parents[4]
adapter = root/'emucap/adapters/rpcs3'
if native_mcp:
    from mcp_owned_builder import prepare_adapter, remap_nousb_plan
    base_adapter=adapter
    adapter=prepare_adapter(root,base_adapter,base_adapter/'experimental/mcp_owned')
    nousb_plan=remap_nousb_plan(nousb_plan,base_adapter,adapter)
thread_writers = native_mcp and (private_nousb or private_watchdog)
if native_mcp and private_watchdog:
    # Rebind the trusted module to the immutable selected source tree; default
    # imports and the original frozen manifest remain byte-identical.
    spec=importlib.util.spec_from_file_location('_emucap_owned_watchdog_builder',adapter/'experimental/watchdog_builder.py')
    selected_watchdog=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(selected_watchdog)
    selected_watchdog.verify_inputs()
    watchdog=selected_watchdog
native_sdk = (adapter / 'work/rpcs3').resolve()
build = (native_sdk / 'build-emucap')
commands = json.loads((build / 'compile_commands.json').read_text())
identity_sdk = '--identity-sdk' in sys.argv
lifecycle_sdk = '--lifecycle-sdk' in sys.argv
private_input_sdk = '--private-input-sdk' in sys.argv
private_input = '--private-input' in sys.argv
raw_spu = '--raw-spu-lease' in sys.argv
raw_spu_sdk = '--raw-spu-sdk' in sys.argv
sysio_continuation = '--sysio-continuation' in sys.argv
sysio_sdk = '--sysio-sdk' in sys.argv
# BEFORE evidence/cache/overlay/compiler writes. No no-Raw publication path.
if sysio_continuation:
    required={'--static-profile','--own-fields','--hle-vblank','--rsx-turns',
              '--fxo-lifetime','--raw-spu-lease','--private-input'}
    missing=required-set(sys.argv)
    assert not missing, ('SysIO requires actual Raw/private-input compile path',sorted(missing))
assert not sysio_sdk or sysio_continuation, 'SysIO SDK requires its actual opt-in'
record_build = private_input or raw_spu or sysio_continuation
private_evidence = (Path(sys.argv[sys.argv.index('--private-input-evidence')+1])
                    if '--private-input-evidence' in sys.argv else None)
if '--raw-spu-evidence' in sys.argv:
    assert private_evidence is None, 'one evidence directory per compilation'
    private_evidence=Path(sys.argv[sys.argv.index('--raw-spu-evidence')+1])
assert not sysio_continuation or sysio_sdk or private_evidence, 'linked SysIO requires explicit compiler provenance directory'
if private_evidence:private_evidence.mkdir(parents=True,exist_ok=False)
private_records=[]
runtime_marker=nousb_plan['runtime_abi']
syntax_sdk = native_spu_vertical_sdk or native_vfs_sdk or identity_sdk or lifecycle_sdk or private_input_sdk or raw_spu_sdk or sysio_sdk or watchdog_sdk or (native_mcp and '--assembled-mcp-sdk' in sys.argv)
assert not syntax_sdk or '--link' not in sys.argv, 'SDK mode cannot link/run Native'
if not syntax_sdk and not record_build:
    for test in ('scheduler','boundary','dispatch','scheduler-device','scheduler-delegate'):
        subprocess.run(['bash',str(adapter/f'tests/test-{test}.sh')],check=True)
cache = adapter / 'work/scheduler/objects'
cache.mkdir(parents=True, exist_ok=True)
header_hashes = {}
static_profile = '--static-profile' in sys.argv
own_fields = '--own-fields' in sys.argv
hle_commands = '--hle-vblank' in sys.argv
rsx_turns = '--rsx-turns' in sys.argv
fxo_lifetime = '--fxo-lifetime' in sys.argv
assert not own_fields or static_profile, 'own-fields requires the private static birth profile'
assert not hle_commands or static_profile, 'HLE commands require the private static birth profile'
assert not rsx_turns or hle_commands, 'RSX turns require the private HLE/static profile'
assert not fxo_lifetime or rsx_turns, 'FXO lifecycle testing requires the private static/HLE/RSX profile'
assert not private_input or (fxo_lifetime and own_fields), 'private input requires the existing full static/HLE/RSX/FXO diagnostic selection'
assert not private_input_sdk or private_input, 'private input SDK requires its actual source overlay'
assert not raw_spu or (fxo_lifetime and own_fields), 'Raw class capture requires the retained static/HLE/RSX/FXO selection'
assert not raw_spu_sdk or raw_spu, 'Raw SDK requires actual Raw source selection'
# Controller-side provenance, called while effective temporary C++ still exists.
def archive_compiler_record(record,source,index):
    if not private_evidence:return
    saved=private_evidence/'effective-sources'/(f'{index:03d}-'+source.name)
    saved.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(source,saved)
    assert hashlib.sha256(saved.read_bytes()).hexdigest()==record['source_sha256'],('effective C++ changed',source)
    record['effective_source_copy']=str(saved)
    if syntax_sdk:return
    output=Path(record['object']);expected=hashlib.sha256(output.read_bytes()).hexdigest()
    assert record['object_sha256']==expected,('compiled/reused object changed before archive',output)
    archived=private_evidence/'objects'/(f'{index:03d}-'+output.name)
    archived.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(output,archived)
    assert hashlib.sha256(archived.read_bytes()).hexdigest()==expected
    record['object_copy']=str(archived)
    metadata=output.with_suffix('.json')
    saved_meta=private_evidence/'object-metadata'/(f'{index:03d}-'+metadata.name)
    saved_meta.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(metadata,saved_meta)
    record['metadata_copy']=str(saved_meta)
    record['metadata_sha256']=hashlib.sha256(saved_meta.read_bytes()).hexdigest()
    assert record['metadata_sha256']==hashlib.sha256(metadata.read_bytes()).hexdigest()


def digest(path):
    key = str(path)
    if key not in header_hashes:
        header_hashes[key] = hashlib.sha256(path.read_bytes()).hexdigest()
    return header_hashes[key]
def select_raw_endpoint(rows,symbol):
    namespace='_ZN12emucap_rpcs313raw_spu_lease'+('' if symbol=='try_hold_raw_class' else '6detail')
    prefix=namespace+str(len(symbol))+symbol+'E'
    matches=[fields for line in rows if len(fields:=line.split())>=3 and
             fields[-2]=='T' and fields[-1].startswith(prefix)]
    assert len(matches)==1,('Raw endpoint lacks one exact strong namespace definition',symbol,matches)
    return matches[0]
with tempfile.TemporaryDirectory(prefix='rpcs3-native-check-') as tmp:
    overlay = Path(tmp)
    spec = importlib.util.spec_from_file_location('native_hooks', adapter / 'experimental/apply-native-hooks.py')
    hooks = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hooks)
    inputs = sorted({edit[0] for edit in hooks.edits})
    baseline = adapter / 'host/apply-hooks.py'
    pinned = set(inputs)
    for node in ast.walk(ast.parse(baseline.read_text())):
        if isinstance(node, ast.Constant) and isinstance(node.value, str) and node.value.startswith('rpcs3/') and '\n' not in node.value:
            pinned.add(node.value)
    for rel in sorted(pinned):
        dst = overlay / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        if rel.startswith('rpcs3/Emu/emucap/'):
            dst.write_bytes((adapter / 'host' / Path(rel).name).read_bytes())
        else:
            dst.write_bytes(subprocess.check_output(['git', '-C', str(native_sdk),
                                                   'show', '2d103407f8715a4feff64012bd2d195878965822:' + rel]))
    # Layer the independently reviewed baseline (including Galileo's zombie
    # wait) in temporary files; the active cached native inputs are never reset.
    subprocess.run(['python3', str(baseline)], cwd=overlay, check=True)
    seed_private_nousb_system(nousb_plan,native_sdk,overlay)
    # Patched baseline headers are already present in the active immutable
    # include tree. Keep the baseline renderer extension for the pure device
    # overlay, with native relative-include fallback directories below.
    for header in overlay.rglob('*.h'):
        if header.name != 'RSXThread.h': header.unlink()
    subprocess.run(['python3', str(adapter / 'experimental/apply-device-hooks.py'),
                    str(native_sdk), str(overlay / 'rpcs3')], check=True)
    subprocess.run(['python3', str(adapter / 'experimental/apply-ppu-state-hooks.py'),
                    str(native_sdk), str(overlay)], check=True)
    # Foreign typed readers are emitted in their original defining TUs; do not
    # change native typeinfo layout or reinterpret unrelated map containers.
    subprocess.run(['python3', str(adapter / 'experimental/apply-foreign-idm-hooks.py'),
                    str(native_sdk), str(overlay / 'rpcs3')], check=True)
    foreign = json.loads((overlay / 'rpcs3/foreign-idm-manifest.json').read_text())
    # Register the TWO actual local-type providers in their defining Native
    # TUs. Root invokes the guarded identity API; never aggregate identify().
    subprocess.run(['python3',str(adapter/'experimental/apply-diagnostic-identity-hooks.py'),
                    str(native_sdk),str(overlay/'rpcs3')],check=True)
    diagnostic_units=json.loads((overlay/'rpcs3/diagnostic-identity-manifest.json').read_text())
    subprocess.run(['python3',str(adapter/'experimental/apply-lifecycle-state-hooks.py'),
                    str(native_sdk),str(overlay/'rpcs3')],check=True)
    lifecycle_units=json.loads((overlay/'rpcs3/lifecycle-state-manifest.json').read_text())
    for helper in ('vm-globals', 'sysutil', 'bgm-state', 'spu-group-state'):
        subprocess.run(['python3', str(adapter / ('experimental/apply-' + helper + '-hooks.py')),
                        str(native_sdk), str(overlay / 'rpcs3')], check=True)
    subprocess.run(['python3', str(adapter / 'experimental/apply-audio-device-hooks.py'),
                    str(native_sdk), str(overlay / 'rpcs3')], check=True)
    subprocess.run(['python3', str(adapter / 'experimental/apply-rsxaudio-hooks.py'),
                    str(native_sdk), str(overlay)], check=True)
    for original in ((native_sdk / 'Utilities')).rglob('*'):
        if original.suffix not in ('.h', '.hpp', '.inl', '.inc', '.glsl'): continue
        destination = overlay / original.relative_to(native_sdk)
        if not destination.exists():
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(original, destination)
    # Native Loader/../../Utilities and CPU/../Cell relative paths cross these
    # subtrees. Keep one physical header identity for the complete native header
    # closure; libraries/build inputs remain read-only and are never rebuilt.
    for original in ((native_sdk / 'rpcs3')).rglob('*'):
        if original.suffix not in ('.h', '.hpp', '.inl', '.inc', '.glsl'): continue
        destination = overlay / original.relative_to(native_sdk)
        if not destination.exists():
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(original, destination)
    # RSX source TUs also include Core/../RSXThread.h and similar relative
    # parents. Complete this header subtree so those routes cannot re-enter the
    # original physical headers beside our patched pragma-once definitions.
    for original in ((native_sdk / 'rpcs3/Emu/RSX')).rglob('*'):
        if original.suffix not in ('.h', '.hpp', '.inl', '.inc', '.glsl'): continue
        destination = overlay / 'rpcs3' / original.relative_to((native_sdk / 'rpcs3'))
        if not destination.exists():
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(original, destination)
    headers = overlay / 'rpcs3/Emu/emucap'
    headers.mkdir(parents=True, exist_ok=True)
    if native_mcp:
        # The cached SDK predates the atomic MCP tuple accessor. Its bridge and
        # cellPad callers must see the same reviewed host declaration, alongside
        # the single physical pause/observation header set used by Root.
        shutil.copy2(adapter/'host/emucap_rpcs3.h',headers/'emucap_rpcs3.h')
        shutil.copy2(adapter/'host/emucap_rpcs3_observation_guard.h',headers/'emucap_rpcs3_observation_guard.h')
        shutil.copy2(adapter/'experimental/mcp_replay_ingress.h',headers/'mcp_replay_ingress.h')
        for name in ('cold_controller.h','cold_state.h','cold_ack.h','cold_storage.h','parked_pause.h'):
            shutil.copy2(adapter/'experimental'/name,headers/name)
    shutil.copy2(adapter / 'experimental/native_scheduler.h', headers / 'native_scheduler.h')
    shutil.copy2(adapter / 'experimental/native_observe.h', headers / 'native_observe.h')
    shutil.copy2(adapter / 'experimental/native_boundary.h', headers / 'native_boundary.h')
    shutil.copy2(adapter / 'experimental/native_replay.h', headers / 'native_replay.h')
    if native_mcp:
        # Immutable selected sources may be 0444. Only the private generated
        # copies are edited by later composition recipes.
        for staged in headers.iterdir():
            if staged.is_file():staged.chmod(staged.stat().st_mode|0o200)
    for original in (adapter / 'experimental').glob('native_*.h'):
        shutil.copy2(original, headers / original.name)
    if native_mcp:
        for staged in headers.iterdir():
            if staged.is_file():staged.chmod(staged.stat().st_mode|0o200)
    if thread_writers:
        shutil.copy2(adapter/'experimental/private_thread_writer_fence.h',headers/'private_thread_writer_fence.h')
    if class_collection:
        shutil.copy2(adapter/'experimental/class_collection.h',headers/'class_collection.h')
        if (adapter/'experimental/class_policy_context.h').exists():
            shutil.copy2(adapter/'experimental/class_policy_context.h',headers/'class_policy_context.h')
        shutil.copy2(adapter/'host/emucap_rpcs3_fxo_admission.h',headers/'emucap_rpcs3_fxo_admission.h')
    if private_watchdog:
        watchdog.stage_headers(headers)
    shutil.copy2(root / 'emucap/adapters/_common/emucap_producer.h', headers / 'emucap_producer.h')
    for name in ('emucap_rpcs3_cpu.h', 'emucap_rpcs3_memory.h', 'emucap_rpcs3_kernel.h', 'emucap_rpcs3_rsx.h'):
        shutil.copy2(adapter / 'host' / name, headers / name)
    nousb_staged=stage_private_nousb(nousb_plan,headers)
    if '--trace-scheduler' in sys.argv:
        subprocess.run(['python3', str(adapter / 'experimental/apply-scheduler-trace-hooks.py'), str(overlay)], check=True)
    hooks.apply(overlay)
    subprocess.run(['python3',str(adapter/'experimental/apply-native-vfs-preflight.py'),str(headers/'emucap_rpcs3.cpp')],check=True)
    subprocess.run(['python3',str(adapter/'experimental/apply-native-spu-preflight.py'),str(headers/'emucap_rpcs3.cpp')],check=True)
    if native_mcp:
        subprocess.run(['python3',str(adapter/'experimental/apply-mcp-replay-bridge.py'),
                        str(headers/'emucap_rpcs3.cpp')],check=True)
    if native_vfs:
        subprocess.run(['python3',str(adapter/'experimental/apply-native-vfs.py'),str(overlay)],check=True)
    subprocess.run(['python3', str(adapter / 'experimental/apply-dispatch-hooks.py'), str(overlay)], check=True)
    if private_watchdog:
        watchdog.seed_system(native_sdk, overlay)
    if static_profile:
        # SPU's pinned Thread.h shape checker runs before the additive debug
        # friends. All recipes preserve the existing native/poll/foreign bodies.
        # Its standalone SDK overlay flattens rpcs3/; merge its three validated
        # files into our whole-native tree without replacing any prior edits.
        idle_overlay=overlay/'spu-idle-source'
        subprocess.run(['python3',str(adapter/'experimental/apply-spu-compiler-idle-hooks.py'),
                        str(native_sdk),str(idle_overlay)],check=True)
        idle_manifest=json.loads((idle_overlay/'spu-compiler-idle-manifest.json').read_text())
        for item in idle_manifest['files']:
            original=Path(item['original']);destination=overlay/original.relative_to(native_sdk)
            if destination.exists() and destination.read_bytes()!=original.read_bytes():
                raise RuntimeError('SPU idle overlay would replace a previous native edit: '+str(destination))
            destination.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(item['overlay'],destination)
        shutil.rmtree(idle_overlay)
        for helper, destination in (
            ('debug-workers-idle',overlay/'rpcs3'),
            ('ppu-interpreter-state',overlay),('spu-interpreter-state',overlay),
            ('jit-idle',overlay),('cpu-limits',overlay/'rpcs3'),('static-profile',overlay)):
            subprocess.run(['python3',str(adapter/f'experimental/apply-{helper}-hooks.py'),
                            str(native_sdk),str(destination)],check=True)
        subprocess.run(['python3',str(adapter/'experimental/apply-static-worker-hooks.py'),str(overlay)],check=True)
        if own_fields:
            for helper,destination in (
                ('libio-state',overlay/'rpcs3'),('game-state',overlay/'rpcs3'),
                ('avconf',overlay/'rpcs3'),('video-config',overlay/'rpcs3'),
                ('usio-state',overlay/'rpcs3'),('small-metadata',overlay/'rpcs3'),
                ('service-counters',overlay)):
                subprocess.run(['python3',str(adapter/f'experimental/apply-{helper}-hooks.py'),
                                str(native_sdk),str(destination)],check=True)
            subprocess.run(['python3',str(adapter/'experimental/apply-native-service-bindings.py'),str(overlay)],check=True)
    if hle_commands:
        # Preserve prior composed headers/EOF readers. Every source which can
        # call a PPU command method is recompiled below, including ThinLTO roots.
        gcm=overlay/'rpcs3/Emu/Cell/Modules/cellGcmSys.cpp'
        gcm.parent.mkdir(parents=True,exist_ok=True)
        if not gcm.exists():gcm.write_bytes(subprocess.check_output(['git','-C',str(native_sdk),'show','HEAD:rpcs3/Emu/Cell/Modules/cellGcmSys.cpp']))
        subprocess.run(['python3',str(adapter/'experimental/apply-hle-command-hooks.py'),str(overlay)],check=True)
    if rsx_turns:
        for relative in ('rpcs3/Emu/RSX/RSXFIFO.cpp','rpcs3/Emu/RSX/NV47/HW/nv406e.cpp'):
            dst=overlay/relative
            if not dst.exists():
                dst.parent.mkdir(parents=True,exist_ok=True)
                dst.write_bytes(subprocess.check_output(['git','-C',str(native_sdk),'show','HEAD:'+relative]))
        subprocess.run(['python3',str(adapter/'experimental/apply-fifo-state-hooks.py'),
                        str(native_sdk),str(overlay)],check=True)
        subprocess.run(['python3',str(adapter/'experimental/apply-rsx-turn-hooks.py'),str(overlay)],check=True)
    cold_targets=('rpcs3/Emu/System.cpp','rpcs3/Emu/RSX/RSXThread.cpp',
                  'rpcs3/rpcs3qt/gui_application.cpp','rpcs3/headless_application.cpp')
    if cold_controller:
        subprocess.run(['python3',str(adapter/'experimental/apply-cold-hooks.py'),
                        str(native_sdk),str(overlay)],check=True)
    fxo_manifest = None
    if fxo_lifetime:
        subprocess.run(['python3',str(adapter/'experimental/apply-fxo-lifetime-hooks.py'),
                        str(native_sdk),str(overlay)],check=True)
        fxo_manifest=json.loads((overlay/'fxo-lifetime-manifest.json').read_text())
        assert not fxo_manifest['complete_hook_coverage'], 'lifecycle diagnostics cannot invent provider coverage'
        if native_mcp:
            subprocess.run(['python3',str(adapter/'experimental/apply-fxo-header-entry-hooks.py'),
                            '--sdk',str(native_sdk),'--overlay',str(overlay)],check=True)
            fxo_manifest['header_entries']=json.loads((overlay/'fxo-header-entry-manifest.json').read_text())
    raw_manifest=None
    if raw_spu:
        shutil.copy2(adapter/'experimental/raw_spu_lease.h',headers/'raw_spu_lease.h')
        subprocess.run(['python3',str(adapter/'experimental/apply-raw-spu-lease-hooks.py'),
                        str(native_sdk),str(overlay/'rpcs3')],check=True)
        raw_manifest=json.loads((overlay/'rpcs3/raw-spu-lease-manifest.json').read_text())
    input_manifest=None
    if private_input:
        if private_nousb:
            for recipe in nousb_plan['recipes']:
                subprocess.run(['python3',recipe,str(native_sdk),str(overlay)],check=True)
        else:
            subprocess.run(['python3',str(adapter/'experimental/apply-native-input-hooks.py'),
                            str(native_sdk),str(overlay)],check=True)
        input_manifest=json.loads((overlay/'private-input-manifest.json').read_text())
        if private_evidence:
            for name in (*input_manifest['source_sha256'], 'private-input-manifest.json',
                         'rpcs3/rpcs3qt/gs_frame.cpp','rpcs3/Emu/RSX/VK/VKGSRender.cpp'):
                destination=private_evidence/'generated'/name;destination.parent.mkdir(parents=True,exist_ok=True)
                effective=overlay/name if (overlay/name).exists() else native_sdk/name
                shutil.copyfile(effective,destination)
    sysio_manifest=None
    if sysio_continuation:
        for name in ('sysio_continuation.h','sysio_publication.h'):
            shutil.copy2(adapter/'experimental'/name,headers/name)
        subprocess.run(['python3',str(adapter/'experimental/apply-sysio-continuation-hooks.py'),
                        str(native_sdk),str(overlay)],check=True)
        sysio_manifest=json.loads((overlay/'sysio-continuation-manifest.json').read_text())
    watchdog_manifest = watchdog.apply(native_sdk, overlay) if private_watchdog else None
    if thread_writers:
        subprocess.run(['python3',str(adapter/'experimental/apply-private-thread-writer-hooks.py'),
                        '--source',str(native_sdk),'--overlay',str(overlay)],check=True)
    spu_vertical_manifest=spu_vertical_builder.apply(adapter,native_sdk,overlay) if native_spu_vertical else None
    pairs = [(overlay / rel, '/' + rel) for rel in inputs if rel.endswith('.cpp')]
    if cold_controller:
        pairs += [(overlay/relative,'/'+relative) for relative in cold_targets]
        pairs.append((adapter/'experimental/cold_controller.cpp','/emucap/emucap_rpcs3.cpp'))
    pairs += [(adapter / 'experimental/native_scheduler.cpp', '/emucap/emucap_rpcs3.cpp')]
    if native_vfs:pairs += [(adapter/'experimental/native_vfs.cpp','/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_observe.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_root.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/admission_observer.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'host/emucap_rpcs3_diagnostic_identity.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter/'experimental/native_lifecycle.cpp','/emucap/emucap_rpcs3.cpp'),
              (adapter/'host/emucap_rpcs3_lifecycle_state.cpp','/emucap/emucap_rpcs3.cpp')]
    for unit in lifecycle_units['units']:
        pairs.append((Path(unit['overlay']),'/'+str(Path(unit['original']).relative_to(native_sdk/'rpcs3'))))
    for unit in diagnostic_units['units']:
        pairs.append((Path(unit['overlay']),'/'+str(Path(unit['original']).relative_to((native_sdk / 'rpcs3')))))
    pairs += [(adapter / 'experimental/native_fxo_lifetime.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/fxo_lifecycle_gate.cpp', '/emucap/emucap_rpcs3.cpp')]
    if raw_spu:
        pairs.append((adapter/'experimental/raw_spu_lease.cpp','/emucap/emucap_rpcs3.cpp'))
        for unit in raw_manifest['units']:
            effective=Path(unit['overlay']);relative=str(effective.relative_to(overlay))
            pairs.append((effective,'/'+relative))
            if private_evidence:
                destination=private_evidence/'generated'/relative;destination.parent.mkdir(parents=True,exist_ok=True)
                shutil.copyfile(effective,destination)
    if sysio_continuation:
        pairs += [(adapter/'experimental/sysio_continuation.cpp','/emucap/emucap_rpcs3.cpp'),
                  (adapter/'host/emucap_rpcs3_sysio_continuation.cpp','/emucap/emucap_rpcs3.cpp')]
        for unit in sysio_manifest['units']:
            effective=Path(unit['overlay']);relative=str(effective.relative_to(overlay))
            pairs.append((effective,'/'+relative))
            if private_evidence:
                destination=private_evidence/'generated'/relative;destination.parent.mkdir(parents=True,exist_ok=True)
                shutil.copyfile(effective,destination)
    input_roots=[]
    if private_input:
        pairs += [((nousb_staged[name] if private_nousb else adapter/'experimental'/name),'/emucap/emucap_rpcs3.cpp')
                  for name in ('native_input_profile.cpp','private_input_config_v1.cpp')]
        if private_nousb:
            pairs += [(nousb_staged[name],'/emucap/emucap_rpcs3.cpp')
                      for name in ('native_nousb_profile.cpp','private_nousb.cpp')]
        pairs.append((adapter/'host/emucap_rpcs3_pad_state.cpp','/emucap/emucap_rpcs3.cpp'))
        input_roots=[relative for relative in input_manifest['source_sha256'] if relative.endswith('.cpp')]
        # These inline guards need actual callers recompiled as well as their
        # defining headers. No archive extraction is used as coverage proof.
        import re
        inline_callers=[]
        for original in (native_sdk/'rpcs3').rglob('*.cpp'):
            if re.search(r'\bpad::(?:set_enabled|reset|SetIntercepted)\s*\(',original.read_text(errors='replace')):
                inline_callers.append(str(original.relative_to(native_sdk)))
        input_roots=sorted(set(input_roots+inline_callers+(nousb_plan['native_units'] if private_nousb else [])))
        for relative in input_roots:
            unit=overlay/relative
            if not unit.exists():
                unit.parent.mkdir(parents=True,exist_ok=True)
                unit.write_bytes(subprocess.check_output(['git','-C',str(native_sdk),'show','HEAD:'+relative]))
            pairs.append((unit,'/'+relative))
        (overlay/'private-input-callers.json').write_text(json.dumps({'recompiled':input_roots,
            'inline_callers':sorted(inline_callers),'complete_writer_coverage':False},indent=2))
    if fxo_manifest:
        for unit in fxo_manifest['units']:
            if unit['kind']=='translation_unit':
                pairs.append((overlay/unit['path'],'/'+unit['path']))
    pairs += [(adapter / 'experimental/native_boundary.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_replay.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_resources.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_lv2.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_vm.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_ppu.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_prx.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_ipc.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_audio.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_timers.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter / 'experimental/native_vblank.cpp', '/emucap/emucap_rpcs3.cpp')]
    for name in ('cellAudio.cpp', 'sys_rsxaudio.cpp'):
        pairs.append((next(overlay.rglob(name)), '/' + ('Cell/Modules/' if name == 'cellAudio.cpp' else 'Cell/lv2/') + name))
    for name in ('sys_memory.cpp', 'cellSysutil.cpp'):
        pairs.append((next(overlay.rglob(name)), '/' + ('Cell/Modules/' if name == 'cellSysutil.cpp' else 'Cell/lv2/') + name))
    for name in ('emucap_rpcs3_audio.cpp', 'emucap_rpcs3_rsxaudio.cpp', 'emucap_rpcs3_vm_globals.cpp', 'emucap_rpcs3_sysutil.cpp', 'emucap_rpcs3_npdrm_keys.cpp', 'emucap_rpcs3_pagefault.cpp', 'emucap_rpcs3_bgm_state.cpp', 'emucap_rpcs3_spu_group_state.cpp'):
        pairs.append((adapter / 'host' / name, '/emucap/emucap_rpcs3.cpp'))
    pairs += [(adapter / 'host/emucap_rpcs3_foreign_idm.cpp', '/emucap/emucap_rpcs3.cpp')]
    for unit in foreign['units']:
        original = Path(unit['original'])
        pairs.append((Path(unit['overlay']), '/' + str(original.relative_to((native_sdk / 'rpcs3')))))
    pairs += [(adapter / 'host/emucap_rpcs3_device.cpp', '/emucap/emucap_rpcs3.cpp')]
    pairs += [(root / 'emucap/adapters/_common/emucap_producer.cpp', '/emucap/emucap_producer.cpp')]
    if static_profile:
        pairs += [(adapter/'experimental'/name,'/emucap/emucap_rpcs3.cpp') for name in ('native_profile.cpp','native_runtime.cpp')]
        for name in ('PPUInterpreter.cpp','SPUInterpreter.cpp','SPUCommonRecompiler.cpp','GDB.cpp'):
            unit=next(overlay.rglob(name));pairs.append((unit,'/'+str(unit.relative_to(overlay/'rpcs3'))))
        for name in ('ppu_interpreter_state','spu_interpreter_state','spu_compiler_idle','debug_workers_idle','jit_idle','cpu_limits'):
            pairs.append((adapter/f'host/emucap_rpcs3_{name}.cpp','/emucap/emucap_rpcs3.cpp'))
    if own_fields:
        pairs += [(adapter/'experimental'/name,'/emucap/emucap_rpcs3.cpp') for name in ('native_own_fields.cpp','native_services.cpp')]
        for relative in ('Cell/Modules/sys_io_.cpp','Cell/Modules/cellAvconfExt.cpp','Cell/lv2/sys_game.cpp',
                         'RSX/Utils/rsx_utils.cpp','Cell/Modules/cellResc.cpp','Io/usio.cpp',
                         'Cell/Modules/cellGameExec.cpp','Cell/Modules/cellSysutilNpEula.cpp','Cell/lv2/sys_config.cpp'):
            pairs.append((overlay/'rpcs3/Emu'/relative,'/Emu/'+relative))
        for name in ('gcm_config','libio_state','game_state','avconf','video_config','usio_state','small_metadata','service_counters'):
            pairs.append((adapter/f'host/emucap_rpcs3_{name}.cpp','/emucap/emucap_rpcs3.cpp'))
    # The adapter's scheduler/VBlank objects reference the opt-in sidecar even
    # when its HLE profile is off; no unselected native command body is altered.
    pairs += [(adapter/'experimental/native_hle_commands.cpp','/emucap/emucap_rpcs3.cpp')]
    pairs += [(adapter/('experimental/native_rsx_turn.cpp' if rsx_turns else 'experimental/native_rsx_turn_disabled.cpp'),'/emucap/emucap_rpcs3.cpp')]
    if rsx_turns:
        pairs.append((adapter/'host/emucap_rpcs3_fifo_state.cpp','/emucap/emucap_rpcs3.cpp'))
        pairs.append((overlay/'rpcs3/Emu/RSX/RSXFIFO.cpp','/Emu/RSX/RSXFIFO.cpp'))
        pairs.append((overlay/'rpcs3/Emu/RSX/NV47/HW/nv406e.cpp','/Emu/RSX/NV47/HW/nv406e.cpp'))
    if hle_commands:
        roots=['Cell/PPUThread.cpp','Cell/PPUModule.cpp','RSX/RSXThread.cpp','RSX/rsx_methods.cpp',
               'Cell/lv2/sys_ppu_thread.cpp','Cell/lv2/sys_interrupt.cpp','Cell/Modules/cellFs.cpp',
               'Cell/Modules/cellVdec.cpp','Cell/Modules/cellGcmSys.cpp']
        actual=set()
        for src in ((native_sdk / 'rpcs3')).rglob('*.cpp'):
            import re
            if re.search(r'\bcmd_(?:push|list|pop|wait|get)\b',src.read_text(errors='replace')):actual.add(str(src.relative_to((native_sdk / 'rpcs3/Emu'))))
        assert actual==set(roots)-{'Cell/Modules/cellGcmSys.cpp'},('native command caller coverage changed',actual)
        for rel in roots:
            src=overlay/'rpcs3/Emu'/rel
            if not src.exists():
                src.parent.mkdir(parents=True,exist_ok=True)
                src.write_bytes(subprocess.check_output(['git','-C',str(native_sdk),'show','HEAD:rpcs3/Emu/'+rel]))
            pairs.append((src,'/Emu/'+rel))
        (overlay/'hle-command-roots.json').write_text(json.dumps({'recompiled_callers':roots,'out_of_line_definitions':'Cell/PPUThread.cpp'},indent=2))
    if native_mcp:
        # Root's NoWD companion reaches the canonical Root/Observe headers
        # through the selected NoWD header. Compile its byte-identical body
        # beside those same headers so quote lookup cannot load a second set.
        canonical_root=headers/'native_root.cpp'
        root_source=adapter/'experimental/native_root.cpp'
        shutil.copyfile(root_source,canonical_root)
        assert canonical_root.read_bytes()==root_source.read_bytes()
        pairs=[(canonical_root if source==root_source else source,suffix)
               for source,suffix in pairs]
    if private_watchdog:
        pairs = watchdog.route_pairs(pairs, overlay, headers)
    if native_mcp and fxo_manifest and 'header_entries' in fxo_manifest:
        pairs += [(overlay/row['path'],'/'+row['path']) for row in fxo_manifest['header_entries']['entries']]
    if thread_writers:
        pairs += [(overlay/'Utilities/Thread.cpp','/Utilities/Thread.cpp'),
                  (adapter/'experimental/private_thread_writer_fence.cpp','/emucap/emucap_rpcs3.cpp')]
    # Fingerprint every generated header and its overlay generator. No runtime
    # path enters the signature, so temporary directory names do not force rebuild.
    generated = {str(path.relative_to(overlay)): digest(path) for path in overlay.rglob('*') if path.suffix in ('.h', '.hpp', '.inl', '.inc', '.glsl')}
    if record_build and private_evidence:
        # Preserve every effective physical header before TemporaryDirectory
        # cleanup, including friends emitted by earlier recipes and aliases.
        for relative,expected in generated.items():
            destination=private_evidence/'generated'/relative
            destination.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(overlay/relative,destination)
            assert hashlib.sha256(destination.read_bytes()).hexdigest()==expected
    # Adding the optional, uniquely named out-of-line sidecar header cannot
    # affect unrelated include resolution. Its actual users remain dependency
    # hashed; preserve the existing cache key for TUs which never include it.
    stable_names=[p for p in generated if Path(p).suffix in ('.h','.hpp') and not p.endswith(('/native_hle_commands.h','/native_rsx_turn.h','/native_root.h','/native_fxo_lifetime.h','/raw_spu_lease.h','/sysio_continuation.h','/sysio_publication.h'))]
    if private_nousb:
        stable_names=[p for p in stable_names if not p.endswith(('/native_nousb_profile.h','/private_nousb.h','/private_nousb_state.h','/private_input_config_v1.h'))]
    overlay_signature = b'native-overlay-v4-private-quote-first' + json.dumps(sorted(stable_names)).encode()
    # A defining TU can be shared by foreign/VM/scalar overlays. Compile/link
    # its final composed source once, never duplicate the same object at link.
    if native_spu_vertical:pairs=spu_vertical_builder.route_pairs(pairs,overlay)
    unique_pairs=[];seen_sources={}
    for source,suffix in pairs:
        key=source.resolve()
        if key in seen_sources:
            earlier=next(row for row in commands if row['file'].endswith(seen_sources[key]))
            current=next(row for row in commands if row['file'].endswith(suffix))
            assert earlier['file']==current['file'],('ambiguous native TU command',key)
            continue
        seen_sources[key]=suffix;unique_pairs.append((source,suffix))
    pairs=unique_pairs
    objects = []
    sdk_checked=[]
    for index, (source, suffix) in enumerate(pairs):
        sdk_names=({'System.cpp','sys_game.cpp','lv2.cpp',*watchdog.SOURCES,
                    *(source.name for source,_ in pairs if watchdog.uses_selected_profile(source,headers))} if watchdog_sdk else
                  {'native_observe.cpp','native_root.cpp','sysio_continuation.cpp',
                    'emucap_rpcs3_sysio_continuation.cpp','sys_io_.cpp','sys_event.cpp','sys_ppu_thread.cpp'} if sysio_sdk else
                  {'native_observe.cpp','native_root.cpp','native_lifecycle.cpp','raw_spu_lease.cpp',
                    'sys_spu.cpp','RawSPUThread.cpp'} if raw_spu_sdk else
                  {'native_input_profile.cpp','private_input_config_v1.cpp','emucap_rpcs3_pad_state.cpp',
                    *(Path(p).name for p in input_roots)} if private_input_sdk else
                  {'native_observe.cpp','native_root.cpp','emucap_rpcs3_diagnostic_identity.cpp',
                    'cellNetCtl.cpp','nv4097.cpp'} if identity_sdk else
                   {'native_observe.cpp','native_root.cpp','native_lifecycle.cpp',
                    'emucap_rpcs3_lifecycle_state.cpp','PPUThread.cpp','SPUThread.cpp','sys_fs.cpp'})
        if private_nousb and syntax_sdk:
            sdk_names |= {Path(p).name for p in input_roots}|{name for name in nousb_plan['files'] if name.endswith('.cpp')}|{'emucap_rpcs3_pad_state.cpp'}
        if native_mcp and '--assembled-mcp-sdk' in sys.argv:
            sdk_names={'native_observe.cpp','native_root.cpp','native_boundary.cpp','native_replay.cpp','native_input_profile.cpp','emucap_rpcs3.cpp','cellPad.cpp'}
            if cold_controller:
                sdk_names |= {'cold_controller.cpp','native_rsx_turn.cpp',*(Path(p).name for p in cold_targets)}
        if syntax_sdk and thread_writers:
            sdk_names |= {'Thread.cpp','private_thread_writer_fence.cpp','sys_usbd.cpp',
                          'sys_game.cpp','native_watchdog_profile.cpp'}
        if syntax_sdk and native_mcp and fxo_manifest and 'header_entries' in fxo_manifest:
            sdk_names |= {Path(row['path']).name for row in fxo_manifest['header_entries']['entries']}
        if native_vfs_sdk:sdk_names={'native_vfs.cpp','native_scheduler.cpp','PPUModule.cpp','PPUThread.cpp','lv2.cpp','sys_fs.cpp','emucap_rpcs3.cpp'}
        if native_spu_vertical_sdk:sdk_names={'native_scheduler.cpp','native_replay.cpp','native_profile.cpp','native_runtime.cpp','native_watchdog_profile.cpp',*(Path(x).name for x in spu_vertical_builder.UNITS)}
        if syntax_sdk and source.name not in sdk_names:
            continue
        entry = next(row for row in commands if row['file'].endswith(suffix))
        args = shlex.split(entry['command'])
        output = cache / (source.name + '.o')
        metadata = output.with_suffix('.json')
        diagnostic_flag = '--trace-scheduler' in sys.argv and source.name == 'native_scheduler.cpp'
        static_flag = static_profile and source.name == 'native_observe.cpp'
        own_flag = own_fields and source.name == 'native_observe.cpp'
        fxo_flag = fxo_lifetime and source.name == 'native_fxo_lifetime.cpp'
        input_flag = private_input and source.name == 'native_input_profile.cpp'
        raw_flag = raw_spu and source.name in ('native_observe.cpp','native_lifecycle.cpp','native_root.cpp')
        sysio_flag = sysio_continuation and source.name in ('native_observe.cpp','native_root.cpp','sysio_continuation.cpp')
        signature = hashlib.sha256(entry['command'].encode() + source.read_bytes() +
                                   (adapter / 'experimental/native_scheduler.h').read_bytes() + overlay_signature + (b'diagnostic-trace' if diagnostic_flag else b'') + (b'static-profile' if static_flag else b'') + (b'own-fields' if own_flag else b'') + (b'fxo-hooks' if fxo_flag else b'') + (b'private-input' if input_flag else b'') + (b'raw-class-lease-v1' if raw_flag else b'') + (b'sysio-continuation-v1' if sysio_flag else b'')).hexdigest()
        if private_watchdog and watchdog.uses_selected_profile(source,headers):
            signature = hashlib.sha256(signature.encode()+b'watchdog-profile-layout-v1').hexdigest()
        if native_vfs:signature=hashlib.sha256(signature.encode()+b'native-vfs-direct-syscall-v1').hexdigest()
        if native_spu_vertical:signature=hashlib.sha256(signature.encode()+b'native-spu-mailbox-dma-exit-v1').hexdigest()
        if native_mcp:
            signature = hashlib.sha256(signature.encode()+b'native-mcp-root-publication-v1').hexdigest()
            if cold_controller:
                signature = hashlib.sha256(signature.encode()+b'native-cold-controller-v1').hexdigest()
            if private_nousb:
                signature = hashlib.sha256(signature.encode()+b'native-nousb-root-publication-v1').hexdigest()
            if private_watchdog:
                signature = hashlib.sha256(signature.encode()+b'native-nowd-root-publication-v1').hexdigest()
        reuse = False
        if output.exists() and metadata.exists():
            old = json.loads(metadata.read_text())
            reuse = old['signature'] == signature and all(Path(p).exists() and digest(Path(p)) == h for p, h in old['headers'].items())
            reuse = reuse and all(generated.get(p) == h for p, h in old.get('overlay_headers', {}).items())
            if native_spu_vertical:reuse = reuse and spu_cached_compile_command(old) is not None
        if reuse and not syntax_sdk:
            print('reuse isolated', source.name, flush=True)
            if record_build:private_records.append({'source':str(source.relative_to(overlay)) if source.is_relative_to(overlay) else str(source.relative_to(root)),
                'source_sha256':digest(source),'object':str(output),'object_sha256':digest(output),'reused':True,
                'signature':signature,'command':spu_cached_compile_command(old) if native_spu_vertical else entry['command'],'metadata':json.loads(metadata.read_text())})
            if record_build:archive_compiler_record(private_records[-1],source,index)
            objects.append(str(output))
            continue
        for i, arg in enumerate(args):
            if arg == '-o': args[i + 1] = str(overlay/(source.name+'.syntax.o')) if syntax_sdk else str(output)
            elif arg == '-c': args[i + 1] = str(source)
        native_root = native_sdk
        original_parent = Path(entry['file']).parent
        private_quotes = [headers]
        if original_parent.is_relative_to(native_root):
            private_quotes.append(overlay / original_parent.relative_to(native_root))
        private_quotes += [overlay / 'rpcs3', overlay]
        # Quoted includes search every -iquote BEFORE any -I directory. The
        # original TU parent must therefore be the LAST fallback, or frontend
        # roots pull a second physical util/atomic.hpp beside the private copy.
        quote_args = [part for directory in dict.fromkeys(private_quotes)
                      for part in ('-iquote', str(directory))]
        args[1:1] = ['-I' + str(overlay), '-I' + str(overlay / 'rpcs3'), '-I' + str(adapter / 'experimental'),
                     '-I' + str(adapter / 'host'),
                     '-I' + str((native_sdk / 'rpcs3/Emu/RSX')),
                     '-I' + str((native_sdk / 'rpcs3/Emu/RSX/NV47/FW')),
                     *quote_args, '-iquote', str(original_parent)]
        dependencies = output.with_suffix('.d')
        if not syntax_sdk: args[1:1] = ['-MD', '-MF', str(dependencies)]
        if native_vfs:args.insert(1,'-DEMUCAP_RPCS3_NATIVE_VFS_V1=1')
        if native_spu_vertical:args.insert(1,'-DEMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1=1')
        if diagnostic_flag: args.insert(1, '-DEMUCAP_RPCS3_DIAGNOSTIC_TRACE=1')
        if static_flag: args.insert(1, '-DEMUCAP_RPCS3_STATIC_PROFILE=1')
        if own_flag: args.insert(1, '-DEMUCAP_RPCS3_OWN_FIELDS=1')
        if fxo_flag: args.insert(1, '-DEMUCAP_RPCS3_FXO_LIFETIME_HOOKS=1')
        if input_flag: args.insert(1, '-DEMUCAP_RPCS3_PRIVATE_INPUT=1')
        if raw_flag: args.insert(1, '-DEMUCAP_RPCS3_RAW_SPU_LEASE=1')
        if sysio_flag: args.insert(1, '-DEMUCAP_RPCS3_SYSIO_CONTINUATION=1')
        if private_watchdog and watchdog.uses_selected_profile(source,headers): args.insert(1, '-DEMUCAP_RPCS3_WATCHDOG_PROFILE_LAYOUT=1')
        if class_collection: args.insert(1,'-DEMUCAP_RPCS3_CLASS_COLLECTION_V1=1')
        if native_mcp:
            args.insert(1,'-DEMUCAP_RPCS3_MCP_ROOT_PUBLICATION_V1=1')
            if cold_controller: args.insert(1,'-DEMUCAP_RPCS3_COLD_CONTROLLER=1')
            if private_nousb: args.insert(1,'-DEMUCAP_RPCS3_NOUSB_ROOT_PUBLICATION_V1=1')
            if private_watchdog: args.insert(1,'-DEMUCAP_RPCS3_NOWD_ROOT_PUBLICATION_V1=1')
        if syntax_sdk: args[1:1]=['-fsyntax-only','-O0','-fno-lto']
        print('SDK syntax' if syntax_sdk else 'compile isolated', source.name, flush=True)
        subprocess.run(args, cwd=entry['directory'], check=True)
        if record_build:private_records.append({'source':str(source.relative_to(overlay)) if source.is_relative_to(overlay) else str(source.relative_to(root)),
            'source_sha256':digest(source),'object':str(output),**({'object_sha256':hashlib.sha256(output.read_bytes()).hexdigest()} if not syntax_sdk else {}),'reused':False,'signature':signature,
            'command':[word.replace(str(overlay),'$PRIVATE_OVERLAY') for word in args]})
        if syntax_sdk:
            if record_build:archive_compiler_record(private_records[-1],source,index)
            sdk_checked.append(source.name)
            continue
        assert output.stat().st_size > 0
        headers_used = {}
        overlays_used = {}
        for name in shlex.split(dependencies.read_text().split(':', 1)[1].replace('\\\n', ' ')):
            path = Path(name)
            if not path.is_absolute(): path = Path(entry['directory']) / path
            if path.is_relative_to(overlay):
                relative = str(path.relative_to(overlay))
                if relative in generated: overlays_used[relative] = generated[relative]
                if path.name == 'emucap_build_id.h' and path.parent == headers:
                    assert relative in generated, 'generated build ID lacks preserved overlay hash'
                    continue  # Generated-only: already in overlay_headers, never a Host Source alias.
                if path.suffix == '.h' and path.parent == headers:
                    actual = (root / 'emucap/adapters/_common' / path.name if path.name in {'emucap_producer.h','emucap_front_auth.h'}
                              else watchdog.header_origin(path.name) if private_watchdog and watchdog.header_origin(path.name)
                              else private_nousb_alias(nousb_plan,adapter,path.name))
                    # Base Source and effective overlay can differ after the
                    # intentional include flattening. Track BOTH hashes:
                    # overlays_used above owns the bytes actually compiled.
                    assert relative in generated, 'compiled header alias lacks its effective overlay hash'
                    headers_used[str(actual)] = digest(actual)
                continue
            headers_used[str(path)] = digest(path)
        invalid_headers = [
            {'path': p, 'expected': h,
             'actual': hashlib.sha256(Path(p).read_bytes()).hexdigest() if Path(p).is_file() else None}
            for p,h in headers_used.items()
            if not Path(p).is_file() or hashlib.sha256(Path(p).read_bytes()).hexdigest()!=h
        ]
        assert not invalid_headers, ('metadata header alias missing or differs from actual compiled bytes', invalid_headers)
        metadata_value={'signature': signature, 'headers': headers_used, 'overlay_headers': overlays_used}
        if native_spu_vertical:metadata_value['native_spu_compile_command']=[word.replace(str(overlay),'$PRIVATE_OVERLAY') for word in args]
        metadata.write_text(json.dumps(metadata_value))
        if record_build:archive_compiler_record(private_records[-1],source,index)
        objects.append(str(output))
    if '--link' in sys.argv:
        require_private_nousb_units(nousb_plan,private_records,{source.name:source for source,_ in pairs})
        raw_object_symbols=[]
        nm=shutil.which('llvm-nm-21') or shutil.which('llvm-nm')
        if private_watchdog:
            watchdog_object_symbol = watchdog.object_symbol(private_records, nm)
        if raw_spu:
            expected={'raw_spu_lease.cpp':'try_hold_raw_class','sys_spu.cpp':'try_lock_limits_v1',
                      'RawSPUThread.cpp':'loader_entries_enrolled_v1'}
            for unit,symbol in expected.items():
                records=[r for r in private_records if Path(r['source']).name==unit]
                assert len(records)==1,('missing/duplicate actual Raw defining TU',unit)
                record=records[0];rows=subprocess.check_output([nm,'--defined-only',record['object']],text=True).splitlines()
                selected=select_raw_endpoint(rows,symbol)
                raw_object_symbols.append({'unit':unit,'object':record['object'],
                    'object_sha256':hashlib.sha256(Path(record['object']).read_bytes()).hexdigest(),
                    'symbol':selected[-1],'kind':'T'})
        text = (build / 'build.ninja').read_text()
        start = text.index('build bin/rpcs3:')
        block = text[start:text.index('\n\n', start)]
        line = block.splitlines()[0].split(':', 1)[1].split()[1:]
        main_objects = []
        for word in line:
            if word in ('|', '||'): break
            main_objects.append(word)
        variables = {}
        for row in block.splitlines()[1:]:
            if ' = ' in row:
                key, value = row.strip().split(' = ', 1)
                variables[key] = value.replace('$:', ':').replace('$$', '$')
        # Redirect the native dependency output too; never overwrite link.d.
        flags = shlex.split(variables.get('LINK_FLAGS', ''))
        flags = [word.replace('--dependency-file=rpcs3/CMakeFiles/rpcs3.dir/link.d',
                              '--dependency-file=' + str(overlay / 'experimental-link.d')) for word in flags]
        out = adapter / 'work/scheduler'
        out.mkdir(parents=True, exist_ok=True)
        binary = out / 'rpcs3'
        link = ['/usr/bin/clang++'] + shlex.split(variables.get('FLAGS', '')) + flags
        # Cache only this isolated Docker link's ThinLTO products. Original
        # archives/build cache stay read-only; backend parallelism remains two.
        lto_cache = out / 'thinlto-cache'
        lto_cache.mkdir(exist_ok=True)
        link += ['-Wl,--thinlto-jobs=2', '-Wl,--thinlto-cache-dir=' + str(lto_cache),
                 '-Wl,--thinlto-cache-policy=cache_size_bytes=1073741824:prune_interval=1200s']
        # Retain the actual out-of-line definitions after ThinLTO. The same
        # symbols were checked strong in each of the THREE selected objects.
        link += ['-Wl,-u,'+item['symbol'] for item in raw_object_symbols]
        if sysio_continuation: link += ['-Wl,--no-undefined']
        if private_watchdog:
            link += ['-Wl,--no-undefined', '-Wl,-u,' + watchdog.SYMBOL]
        link += objects + main_objects + ['-o', str(binary)]
        link += shlex.split(variables.get('LINK_PATH', '')) + shlex.split(variables['LINK_LIBRARIES'])
        assert not any('--whole-archive' in arg for arg in link), 'override objects require ordinary archive extraction'
        print('link isolated scheduler executable', binary, flush=True)
        subprocess.run(link, cwd=build, check=True)
        print('linked', binary, flush=True)
        if private_watchdog:
            watchdog_symbol = watchdog.linked_symbol(binary, nm)
            (private_evidence/'private-watchdog-abi-symbol.txt').write_text(watchdog_symbol)
            (private_evidence/'private-watchdog-object-symbol.txt').write_text(watchdog_object_symbol)
            (private_evidence/'link-command.json').write_text(json.dumps(link,indent=2)+'\n')
        if raw_spu:
            rows=subprocess.check_output([nm,'--defined-only',str(binary)],text=True).splitlines()
            for item in raw_object_symbols:
                matches=[line for line in rows if line.split()[-1]==item['symbol']]
                assert len(matches)==1 and matches[0].split()[-2]=='T',('Raw endpoint missing/weak in executable',item)
            if private_evidence:
                (private_evidence/'raw-object-symbols.json').write_text(json.dumps(raw_object_symbols,indent=2)+'\n')
                (private_evidence/'link-command.json').write_text(json.dumps(link,indent=2)+'\n')
                shutil.copy2(binary,private_evidence/'rpcs3')
        if private_input:
            symbols=subprocess.check_output([shutil.which('llvm-nm-21') or shutil.which('llvm-nm'),'--defined-only',str(binary)],text=True)
            assert any(line.split()[-1]=='emucap_private_input_abi_v1' for line in symbols.splitlines()),'missing actual Native private input ABI definition'
            assert runtime_marker.encode() in binary.read_bytes()
            require_private_nousb_abi(nousb_plan,symbols)
            if private_evidence:
                (private_evidence/'private-input-abi-symbol.txt').write_text(''.join(line+'\n' for line in symbols.splitlines() if line.split()[-1]=='emucap_private_input_abi_v1'))
                (private_evidence/'link-command.json').write_text(json.dumps(link,indent=2)+'\n')
        if '--timer-fixture' in sys.argv:
            import os
            subprocess.run(['bash', str(root / 'harness/continuation/rpcs3-timer-build.sh')], check=True)
            os.environ['EMUCAP_RPCS3_FIXTURE_DRIVER'] = 'timer_fixture.py'
        tags = [sys.argv[i + 1] for i, arg in enumerate(sys.argv[:-1]) if arg == '--fixture']
        for tag in tags:
            subprocess.run(['bash', str(adapter / 'experimental/run-native-fixture.sh'), tag], check=True)
        if len(tags) > 1:
            results = [json.loads((root / 'evidence/continuation-linux' / tag / 'result.json').read_text()) for tag in tags]
            first = results[0]
            for result in results[1:]:
                for phase in ('initial', 'workers_started', 'control_written_frozen', 'joined'):
                    assert result[phase] == first[phase], ('fresh-process scheduler divergence', phase)
            comparison = {'passed': True, 'tags': tags, 'positions_and_registers_and_memory_equal': True,
                          'executable_sha256': first['executable_sha256']}
            (root / 'evidence/continuation-linux/rpcs3-native-fixed-comparison.json').write_text(json.dumps(comparison, indent=2))
            print('fresh-process fixture clocks/order/hashes/registers/checkpoints identical', flush=True)
        timer_tags = [sys.argv[i + 1] for i, arg in enumerate(sys.argv[:-1]) if arg == '--timer-proof']
        if timer_tags:
            import os
            subprocess.run(['bash', str(root / 'harness/continuation/rpcs3-timer-build.sh')], check=True)
            timer_environment = dict(os.environ, EMUCAP_RPCS3_FIXTURE_DRIVER='timer_fixture.py')
            for tag in timer_tags:
                subprocess.run(['bash', str(adapter / 'experimental/run-native-fixture.sh'), tag], env=timer_environment, check=True)
            results = [json.loads((root / 'evidence/continuation-linux' / tag / 'result.json').read_text()) for tag in timer_tags]
            first = results[0]
            for result in results[1:]:
                for phase in ('initial', 'workers_started', 'control_written_frozen', 'joined'):
                    assert result[phase] == first[phase], ('fresh-process native timer divergence', phase)
                assert result['timer_events'] == first['timer_events']
                assert result['oneshot_logical_ticks'] == first['oneshot_logical_ticks']
            (root / 'evidence/continuation-linux/rpcs3-native-timer-comparison.json').write_text(json.dumps(
                {'passed': True, 'tags': timer_tags, 'executable_sha256': first['executable_sha256'],
                 'events': first['timer_events'], 'logical_ticks': first['oneshot_logical_ticks']}, indent=2))
            print('actual native oneshot/periodic timer events and clock identical across fresh processes', flush=True)
        vblank_tags = [sys.argv[i + 1] for i, arg in enumerate(sys.argv[:-1]) if arg == '--vblank-proof']
        if vblank_tags:
            import os
            subprocess.run(['bash', str(root / 'harness/continuation/rpcs3-vblank-build.sh')], check=True)
            vblank_environment = dict(os.environ, EMUCAP_RPCS3_FIXTURE_DRIVER='vblank_fixture.py')
            for tag in vblank_tags:
                subprocess.run(['bash', str(adapter / 'experimental/run-native-fixture.sh'), tag], env=vblank_environment, check=True)
            results = [json.loads((root / 'evidence/continuation-linux' / tag / 'result.json').read_text()) for tag in vblank_tags]
            first = results[0]
            for result in results[1:]:
                for phase in ('initial', 'workers_started', 'control_written_frozen', 'joined'):
                    assert result[phase] == first[phase], ('fresh-process native VBlank divergence', phase)
                assert result['vblank_events'] == first['vblank_events']
                assert result['vblank_logical_rate'] == first['vblank_logical_rate']
            (root / 'evidence/continuation-linux/rpcs3-native-vblank-comparison.json').write_text(json.dumps(
                {'passed': True, 'tags': vblank_tags, 'executable_sha256': first['executable_sha256'],
                 'events': first['vblank_events'], 'clock': first['vblank_logical_rate']}, indent=2))
            print('actual native RSX VBlank 60Hz events/driver timestamps identical across fresh processes', flush=True)
if record_build and private_evidence:
    selected_sources=([Path(__file__),*(private_nousb_source(nousb_plan,adapter,name) for name in
                  ('native_input_profile.h','native_input_profile.cpp','private_input_config_v1.h','private_input_config_v1.cpp')),
                  (Path(nousb_plan['recipes'][0]).with_name('apply-native-input-hooks.py') if private_nousb else adapter/'experimental/apply-native-input-hooks.py'),
                  adapter/'host/emucap_rpcs3_pad_state.h',adapter/'host/emucap_rpcs3_pad_state.cpp'] if private_input else [])
    if private_nousb:selected_sources += [Path(p) for p in nousb_plan['source_inputs']]
    if raw_spu:
        selected_sources += [Path(__file__),*(adapter/'experimental'/p for p in (
            'native_root.h','native_root.cpp','native_observe.h','native_observe.cpp',
            'native_lifecycle.h','native_lifecycle.cpp','raw_spu_lease.h','raw_spu_lease.cpp',
            'apply-raw-spu-lease-hooks.py','native_fxo_lifetime.h','native_fxo_lifetime.cpp',
            'fxo_lifecycle_gate.h','fxo_lifecycle_gate.cpp')),
            adapter/'host/emucap_rpcs3_lifecycle_state.h',adapter/'host/emucap_rpcs3_lifecycle_state.cpp']
    if sysio_continuation:
        selected_sources += [adapter/'experimental'/name for name in
            ('sysio_continuation.h','sysio_continuation.cpp','sysio_publication.h','apply-sysio-continuation-hooks.py')]
        selected_sources += [adapter/'host'/name for name in
            ('emucap_rpcs3_sysio_continuation.h','emucap_rpcs3_sysio_continuation.cpp')]
    if private_watchdog:
        selected_sources += watchdog.source_inputs()
    if native_mcp:
        selected_sources += [p for folder in ('experimental','host')
            for p in (adapter/folder).rglob('*')
            if p.is_file() and '__pycache__' not in p.parts]
    source_inputs={str(p.relative_to(root)):hashlib.sha256(p.read_bytes()).hexdigest()
        for p in selected_sources}
    receipt={'sysio_continuation':sysio_continuation,'schema':1,'private_input':private_input,'raw_spu_lease':raw_spu,'runtime_abi':runtime_marker if private_input else 'raw-spu-class-lease-v1','sdk_only':syntax_sdk,
             'admission_supported':False,'source_sha256':source_inputs,'generated_sha256':generated,
             'native_callers':input_roots,'compiler_records':private_records}
    receipt['native_vfs']=dict(native_vfs_selection,compiled=native_vfs and not syntax_sdk)
    receipt['native_spu_vertical']={'enabled':native_spu_vertical,'compiled':native_spu_vertical and not syntax_sdk,
        'mode':spu_vertical_builder.MODE,'runtime_abi':spu_vertical_builder.ABI,
        'source_hooks':spu_vertical_manifest,'public_support':False}

    if native_mcp:
        receipt.update(native_mcp_selected=True,compiled_native_mcp=not syntax_sdk,
            class_collection_selected=class_collection,compiled_class_collection=class_collection and not syntax_sdk,
            cold_controller_selected=cold_controller,
            compiled_cold_controller=cold_controller and not syntax_sdk,
            cold_controller_runtime_requirement='development-ready-v1',
            mcp_native_runtime_proven=False,full_kernel_devices=False)
    if private_nousb:
        receipt['private_nousb']=True
        receipt['private_nousb_defining_units']=nousb_plan['native_units']
        receipt['private_nousb_birth_freeze_sha256']=nousb_plan['birth_freeze_sha256']
        receipt['private_nousb_guest_recipe_sha256']=nousb_plan['guest_recipe_sha256']
    if sysio_continuation:
        receipt['sysio_overlay']=sysio_manifest
        receipt['sysio_defining_units']=['rpcs3/Emu/Cell/Modules/sys_io_.cpp','rpcs3/Emu/Cell/lv2/sys_event.cpp','rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp',
            'experimental/sysio_continuation.cpp','host/emucap_rpcs3_sysio_continuation.cpp']
        receipt['sysio_capture_mode']='complete-envelope companion; no sealed Partial mutation'
    if private_watchdog:
        receipt.update(compiled_private_watchdog=not syntax_sdk, private_watchdog_runtime_abi=watchdog.ABI,
                       private_watchdog_overlay=watchdog_manifest, private_watchdog_capture_wired=False)
    for relative,expected in source_inputs.items():
        destination=private_evidence/'source-inputs'/relative
        destination.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(root/relative,destination)
        assert hashlib.sha256(destination.read_bytes()).hexdigest()==expected
    if not syntax_sdk:
        archived_metadata={}
        for record in private_records:
            original=Path(record['object']).with_suffix('.json')
            destination=private_evidence/'object-metadata'/original.name
            destination.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(original,destination)
            archived_metadata[original.name]=hashlib.sha256(destination.read_bytes()).hexdigest()
        receipt['object_metadata_sha256']=archived_metadata
    if '--link' in sys.argv:receipt['binary_sha256']=hashlib.sha256(binary.read_bytes()).hexdigest()
    manifest_path=private_evidence/'compiler-input-manifest.json'
    manifest_path.write_text(json.dumps(receipt,sort_keys=True,indent=2)+'\n')
    if '--link' in sys.argv:
        binding={key:receipt[key] for key in ('schema','private_input','runtime_abi','sdk_only','admission_supported','binary_sha256','source_sha256')}
        binding=private_nousb_binding(nousb_plan,binding)
        binding['compiler_input_manifest_sha256']=hashlib.sha256(manifest_path.read_bytes()).hexdigest()
        if private_watchdog:
            binding.update(watchdog.binding_fields(receipt, private_evidence/'private-watchdog-abi-symbol.txt'))
            (private_evidence/'private-watchdog-native-binding.json').write_text(json.dumps(binding,sort_keys=True,indent=2)+'\n')
        if sysio_continuation:
            # Only reached after a successful executable link with no-undefined.
            sysio_binding=dict(binding,sysio_compiled=True,diagnostic_only=True,
                compiler_input_manifest_sha256=hashlib.sha256(manifest_path.read_bytes()).hexdigest())
            (private_evidence/'sysio-native-binding.json').write_text(json.dumps(sysio_binding,sort_keys=True,indent=2)+'\n')
        if raw_spu:
            binding['raw_spu_lease']=True
            binding['raw_object_symbols_sha256']=hashlib.sha256((private_evidence/'raw-object-symbols.json').read_bytes()).hexdigest()
            (private_evidence/'raw-spu-native-binding.json').write_text(json.dumps(binding,sort_keys=True,indent=2)+'\n')
        else:
            binding['abi_symbol_sha256']=hashlib.sha256((private_evidence/'private-input-abi-symbol.txt').read_bytes()).hexdigest()
            (private_evidence/'private-input-native-binding.json').write_text(json.dumps(binding,sort_keys=True,indent=2)+'\n')
if syntax_sdk:
    assert set(sdk_checked)==sdk_names
    print('projection SDK syntax PASS:',','.join(sdk_checked),
          '; no Native link/run or cached object/dependency writes')
else:
    print('native scheduler and', len(inputs), 'patched inputs compiled; active inputs/objects untouched')
