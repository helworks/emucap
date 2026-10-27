#!/usr/bin/env python3
"""Focused immutable RawSPU SDK fixture: three syntax TUs + genuine mutex run.

Never link RPCS3, call its services or write cached objects. The existing builder
is COPIED and narrowed in /tmp solely to reuse its canonical private include
closure. Its working source and selection remain untouched.
"""
from pathlib import Path
import hashlib
import importlib.util
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile

assert Path('/.dockerenv').exists(),'run through the project Linux Docker runner'
sys.dont_write_bytecode=True
ROOT=Path('/home/helena/dev/helworks-emu')
adapter=ROOT/'emucap/adapters/rpcs3'
sdk=(adapter/'work/rpcs3').resolve()
out=ROOT/'evidence/continuation-linux'/('rpcs3-raw-spu-lease-sdk-source-'+(sys.argv[1] if len(sys.argv)>1 else '1'))
out.mkdir(exist_ok=False)
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
inputs=sorted(p for folder in ('experimental','host') for p in (adapter/folder).iterdir()
              if p.is_file() and p.suffix in ('.h','.hpp','.cpp','.py'))
inputs += [adapter/'tests'/name for name in ('raw_spu_lease_test.cpp','test-raw-spu-lease-sdk.py','test-raw-spu-lease.sh')]
hashes={p:sha(p) for p in inputs}
for p in inputs:
    target=out/p.relative_to(adapter);target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(p,target)
assert all(sha(p)==value for p,value in hashes.items()),'input changed during immutable snapshot'
watched=[sdk/p for p in ('rpcs3/Emu/Cell/lv2/sys_spu.cpp','rpcs3/Emu/Cell/RawSPUThread.cpp','rpcs3/Emu/Cell/SPUThread.cpp',
    'rpcs3/Emu/Cell/SPUThread.h','Utilities/mutex.h','Utilities/mutex.cpp',
    'build-emucap/compile_commands.json','build-emucap/build.ninja','build-emucap/CMakeCache.txt')]
before={p:sha(p) for p in watched}
receipt={'scope':'SDK syntax and genuine mutex fixture; no Native emulator execution or global coverage',
    'files':[{'path':str(p.relative_to(ROOT)),'sha256':value} for p,value in hashes.items()],
    'native_cache_inputs_before':{str(p):value for p,value in before.items()},'status':'snapshot frozen'}
(out/'manifest.json').write_text(json.dumps(receipt,indent=2)+'\n')
with tempfile.TemporaryDirectory(prefix='rpcs3-raw-spu-sdk-') as temporary:
    work=Path(temporary);mirror=work/'adapter'
    for folder in ('experimental','host','tests'):shutil.copytree(out/folder,mirror/folder)
    (mirror/'work').mkdir();(mirror/'work/rpcs3').symlink_to(sdk,target_is_directory=True)
    sys.path.insert(0,str(mirror/'experimental'))
    spec=importlib.util.spec_from_file_location('raw_hooks',mirror/'experimental/apply-raw-spu-lease-hooks.py')
    hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
    original=(sdk/'rpcs3'/hooks.RELATIVE).read_bytes()
    # Composition/idempotence/definition drift and destination confinement.
    prior=original+b'\n// independent prior EOF observer remains intact\n'
    patched=hooks.patch(prior)
    assert patched.startswith(prior) and hooks.patch(patched)==patched
    assert hooks.patch(original.replace(b'\n',b'\r\n')).endswith(hooks.BODY.replace('\n','\r\n').encode())
    loaders=(sdk/'rpcs3'/hooks.LOADER_RELATIVE).read_bytes()
    loader_patch,roots=hooks.patch_loaders(loaders)
    assert hooks.patch_loaders(loader_patch)==(loader_patch,roots)
    assert len(roots)==2 and all(root['frame']=='native_fxo_lifetime::outer_root_v1' for root in roots)
    # A removed/damaged entry frame may not leave its enrollment receipt true.
    damaged=loader_patch.replace(b'return emucap_rpcs3::native_fxo_lifetime::outer_root_v1(g_fxo, [&]() {',b'return missing_frame(g_fxo, [&]() {',1)
    try:hooks.patch_loaders(damaged)
    except SystemExit:pass
    else:raise AssertionError('loader gate receipt survived entry damage')
    try:hooks.patch(prior.replace(b'u32 max_raw = 0;',b'u32 max_raw = 1;',1))
    except SystemExit:pass
    else:raise AssertionError('unknown actual fields admitted')
    sealed=work/'overlay';target=sealed/hooks.RELATIVE;target.parent.mkdir(parents=True);target.write_bytes(prior)
    hooks.apply(sdk,sealed);state=(target.read_bytes(),target.stat().st_mtime_ns)
    hooks.apply(sdk,sealed);assert (target.read_bytes(),target.stat().st_mtime_ns)==state
    outside=work/'outside';outside.write_bytes(b'untouched')
    for leaf in ('Emu/Cell/lv2/sys_spu.cpp','Emu/Cell/RawSPUThread.cpp','raw-spu-lease-manifest.json'):
        bad=work/('bad-'+Path(leaf).name);path=bad/leaf;path.parent.mkdir(parents=True);path.symlink_to(outside)
        try:hooks.apply(sdk,bad)
        except SystemExit:pass
        else:raise AssertionError('symlink target admitted')
        assert outside.read_bytes()==b'untouched'
    linked=work/'linked';linked.symlink_to(sealed,target_is_directory=True)
    try:hooks.apply(sdk,linked)
    except SystemExit:pass
    else:raise AssertionError('symlink destination admitted')
    print('RawSPU recipe composition, CRLF, drift and symlink preflight PASS',flush=True)
    # Derived copy only: append the new actual sys_spu EOF bridge and compile
    # exactly its defining TU plus the Native lease adapter (no other SDK gates).
    builder=mirror/'experimental/check-native.py';text=builder.read_text()
    replacements=[
      ("adapter = root / 'emucap/adapters/rpcs3'",'adapter = Path('+repr(str(mirror))+')'),
      ('    unique_pairs=[];seen_sources={}',
       "    subprocess.run(['python3',str(adapter/'experimental/apply-raw-spu-lease-hooks.py'),str(native_sdk),str(overlay/'rpcs3')],check=True)\n"
       "    pairs.append((adapter/'experimental/raw_spu_lease.cpp','/emucap/emucap_rpcs3.cpp'))\n"
       "    pairs.append((overlay/'rpcs3/Emu/Cell/RawSPUThread.cpp','/Emu/Cell/RawSPUThread.cpp'))\n"
       '    unique_pairs=[];seen_sources={}'),
      ('        if syntax_sdk and source.name not in sdk_names:',
       "        sdk_names={'raw_spu_lease.cpp','sys_spu.cpp','RawSPUThread.cpp'}\n        if syntax_sdk and source.name not in sdk_names:"),
      ("        if syntax_sdk: args[1:1]=['-fsyntax-only','-O0','-fno-lto']",
       "        if syntax_sdk: args[1:1]=['-fsyntax-only','-O0','-fno-lto','-MD','-MF',str(overlay/(source.name+'.sdk.d'))]"),
      ('            sdk_checked.append(source.name)',
       '''            dependency_file=overlay/(source.name+'.sdk.d')
            sdk_dependency_rows=[]
            for dependency_name in shlex.split(dependency_file.read_text().split(':',1)[1].replace('\\\\\\n',' ')):
                dependency=Path(dependency_name)
                if not dependency.is_absolute():dependency=Path(entry['directory'])/dependency
                dependency=dependency.resolve()
                if dependency.is_relative_to(overlay):
                    relative=Path('generated')/dependency.relative_to(overlay);current=None
                elif dependency.is_relative_to(adapter):
                    relative=Path('adapter')/dependency.relative_to(adapter)
                    current=root/'emucap/adapters/rpcs3'/dependency.relative_to(adapter)
                elif dependency.is_relative_to(native_sdk):
                    relative=Path('sdk')/dependency.relative_to(native_sdk);current=dependency
                elif dependency.is_relative_to(root):
                    relative=Path('workspace')/dependency.relative_to(root);current=dependency
                else:
                    continue # Standard/compiler headers are external toolchain inputs.
                saved=Path(RAW_SDK_EVIDENCE)/'effective-dependencies'/relative
                saved.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(dependency,saved)
                sdk_dependency_rows.append({'effective_path':str(dependency),'preserved':str(saved),
                    'current_source':str(current) if current else None,'sha256':hashlib.sha256(dependency.read_bytes()).hexdigest()})
            (Path(RAW_SDK_EVIDENCE)/(source.name+'.dependencies.json')).write_text(json.dumps(sdk_dependency_rows,indent=2)+'\\n')
            sdk_checked.append(source.name)''')]
    for old,new in replacements:
        assert text.count(old)==1,old;text=text.replace(old,new,1)
    text='RAW_SDK_EVIDENCE='+repr(str(out))+'\n'+text
    builder.write_text(text)
    (out/'derived-check-native.py').write_text(text)
    subprocess.run(['python3','-B',str(builder),'--static-profile','--own-fields','--hle-vblank',
                    '--rsx-turns','--fxo-lifetime','--lifecycle-sdk'],check=True)
    # Run the SAME lease/Gate fixture with the ACTUAL Native shared_mutex.
    # No fake bool mutex, reconstructed atomic or Native actor/service call.
    commands=json.loads((sdk/'build-emucap/compile_commands.json').read_text())
    entry=next(row for row in commands if row['file'].endswith('/Cell/lv2/sys_spu.cpp'))
    args=shlex.split(entry['command']);compiler=args.pop(0)
    for flag in ('-o','-c'):
        index=args.index(flag);del args[index:index+2]
    unit=work/'native_mutex.cpp'
    unit.write_text('#include "stdafx.h"\n#include "Utilities/mutex.h"\n#include "util/sysinfo.hpp"\n#include <unistd.h>\n'
      '#define EMUCAP_RAW_NATIVE_MUTEX\n#include "'+str(mirror/'tests/raw_spu_lease_test.cpp')+'"\n'
      'namespace logs {registerer::registerer(channel&) {}}\n'
      'namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}\n'
      'namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}\n'
      'void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native notification");}\n')
    subprocess.run([compiler,*args,'-O1','-fno-lto','-UNDEBUG','-ffunction-sections','-fdata-sections',
       '-I'+str(mirror/'experimental'),'-I'+str(mirror/'host'),str(unit),
       str(mirror/'experimental/fxo_lifecycle_gate.cpp'),str(sdk/'Utilities/mutex.cpp'),
       '-Wl,--gc-sections','-latomic','-lpthread','-o',str(work/'native-mutex')],cwd=entry['directory'],check=True)
    subprocess.run([str(work/'native-mutex')],check=True)
    receipt['status']='three SDK syntax TUs + genuine Native mutex fixture passed'
receipt['native_cache_inputs_unchanged']=all(sha(p)==value for p,value in before.items())
assert receipt['native_cache_inputs_unchanged'],'SDK/cache changed'
receipt['copy_scope_note']='All adapter files are snapshot copies only, not a freeze of unrelated in-progress input work.'
dependencies=[row for file in out.glob('*.dependencies.json') for row in json.loads(file.read_text())]
receipt['effective_dependencies']=len(dependencies)
receipt['effective_preserved_mismatches']=[row['preserved'] for row in dependencies if sha(Path(row['preserved']))!=row['sha256']]
receipt['effective_current_changes']=[row['current_source'] for row in dependencies if row['current_source'] and sha(Path(row['current_source']))!=row['sha256']]
receipt['unrelated_snapshot_current_changes']=[str(p.relative_to(ROOT)) for p,value in hashes.items() if sha(p)!=value]
assert not receipt['effective_preserved_mismatches'],'effective dependency copy changed'
(out/'manifest.json').write_text(json.dumps(receipt,indent=2)+'\n')
print('RawSPU focused SDK gate PASS; no Native emulator run, SDK/cache unchanged',flush=True)
