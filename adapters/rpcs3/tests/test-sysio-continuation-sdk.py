#!/usr/bin/env python3
"""Private snapshot + four focused SDK syntax TUs; never link/run RPCS3."""
from pathlib import Path
import hashlib,importlib.util,json,shlex,shutil,subprocess,sys,tempfile
assert Path('/.dockerenv').exists(),'use project Docker runner'
sys.dont_write_bytecode=True
root=Path('/home/helena/dev/helworks-emu');adapter=root/'emucap/adapters/rpcs3';sdk=(adapter/'work/rpcs3').resolve()
out=root/'evidence/continuation-linux'/('rpcs3-sysio-sdk-source-'+(sys.argv[1] if len(sys.argv)>1 else '1'))
out.mkdir(exist_ok=False)
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
inputs=sorted(p for folder in ('experimental','host') for p in (adapter/folder).iterdir() if p.is_file() and p.suffix in ('.h','.hpp','.cpp','.py'))
inputs += [adapter/'tests'/name for name in ('sysio_continuation_test.cpp','test-sysio-continuation.sh','test-sysio-continuation-sdk.py')]
hashes={p:sha(p) for p in inputs}
for p in inputs:
    q=out/p.relative_to(adapter);q.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(p,q)
assert all(sha(p)==value for p,value in hashes.items()),'source changed during snapshot'
watched=[sdk/name for name in ('rpcs3/Emu/Cell/Modules/sys_io_.cpp','rpcs3/Emu/Cell/lv2/sys_event.cpp',
    'rpcs3/Emu/IdManager.h','rpcs3/Emu/Cell/PPUThread.h','Utilities/mutex.h',
    'build-emucap/compile_commands.json','build-emucap/build.ninja','build-emucap/CMakeCache.txt')]
before={p:sha(p) for p in watched}
receipt={'scope':'four focused SDK syntax TUs, no Native link/run; snapshot copies do not freeze unrelated input WIP',
    'files':[{'path':str(p.relative_to(root)),'sha256':value} for p,value in hashes.items()],
    'native_before':{str(p):value for p,value in before.items()},'status':'snapshot frozen'}
(out/'manifest.json').write_text(json.dumps(receipt,indent=2)+'\n')
with tempfile.TemporaryDirectory(prefix='rpcs3-sysio-sdk-') as temporary:
    mirror=Path(temporary)/'adapter'
    for folder in ('experimental','host','tests'):shutil.copytree(out/folder,mirror/folder)
    (mirror/'work').mkdir();(mirror/'work/rpcs3').symlink_to(sdk,target_is_directory=True)
    sys.path.insert(0,str(mirror/'experimental'))
    spec=importlib.util.spec_from_file_location('sysio_hooks',mirror/'experimental/apply-sysio-continuation-hooks.py')
    hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
    for relative in hooks.TARGETS:
        prior=(sdk/relative).read_text()+'\n// independent prior observer\n'
        patched=hooks.transform(relative,prior)
        assert hooks.transform(relative,patched)==patched,'recipe not idempotent'
        if relative.name=='sys_event.cpp':
            send=patched.index('CellError lv2_event_queue::send(')
            assert patched.index('QueueEffects emucap_sysio_effects(*this',send)<patched.index('*notified_thread = false',send)<patched.index('schedule<ppu_thread>(pq',send)
            receive=patched.index('error_code sys_event_queue_receive(')
            assert patched.index('QueueEffects emucap_sysio_effects(ppu',receive)<patched.index('ppu.state += cpu_flag::wait',receive)<patched.index('queue.events.pop_front()',receive)
            assert patched.index('before_delivery(ppu, {std::get<0>(queue.events.front())',receive)<patched.index('std::tie(ppu.gpr[4]',receive)
        else:
            assert 'sysio_native::delay(ppu, 10000, false)' in patched and 'sysio_native::delay(ppu, 100, true)' in patched
            assert 'else thread_ctrl::wait_for(10000)' in patched,'unselected behavior changed'
    print('new sys_io recipe: pre-effect source scope, direct/dequeue order, private fallback, idempotence PASS',flush=True)
    builder=mirror/'experimental/check-native.py';text=builder.read_text()
    replacements=[
      ("adapter = root / 'emucap/adapters/rpcs3'",'adapter = Path('+repr(str(mirror))+')'),
      ('    unique_pairs=[];seen_sources={}',
       "    subprocess.run(['python3',str(adapter/'experimental/apply-sysio-continuation-hooks.py'),str(native_sdk),str(overlay)],check=True)\n"
       "    pairs += [(adapter/'experimental/sysio_continuation.cpp','/emucap/emucap_rpcs3.cpp'),(adapter/'host/emucap_rpcs3_sysio_continuation.cpp','/emucap/emucap_rpcs3.cpp')]\n"
       '    unique_pairs=[];seen_sources={}'),
      ('        if syntax_sdk and source.name not in sdk_names:',
       "        sdk_names={'sys_io_.cpp','sys_event.cpp','sysio_continuation.cpp','emucap_rpcs3_sysio_continuation.cpp'}\n        if syntax_sdk and source.name not in sdk_names:"),
      ("        if syntax_sdk: args[1:1]=['-fsyntax-only','-O0','-fno-lto']",
       "        if syntax_sdk: args[1:1]=['-fsyntax-only','-O0','-fno-lto','-MD','-MF',str(overlay/(source.name+'.sdk.d'))]"),
      ('            sdk_checked.append(source.name)',
       '''            dependency_file=overlay/(source.name+'.sdk.d')
            dependency_rows=[]
            for dependency_name in shlex.split(dependency_file.read_text().split(':',1)[1].replace('\\\\\\n',' ')):
                dependency=Path(dependency_name)
                if not dependency.is_absolute():dependency=Path(entry['directory'])/dependency
                dependency=dependency.resolve()
                if dependency.is_relative_to(overlay):
                    relative=Path('generated')/dependency.relative_to(overlay);current=None
                elif dependency.is_relative_to(adapter):
                    relative=Path('adapter')/dependency.relative_to(adapter);current=root/'emucap/adapters/rpcs3'/dependency.relative_to(adapter)
                elif dependency.is_relative_to(native_sdk):
                    relative=Path('sdk')/dependency.relative_to(native_sdk);current=dependency
                elif dependency.is_relative_to(root):
                    relative=Path('workspace')/dependency.relative_to(root);current=dependency
                else:continue
                saved=Path(SYSIO_EVIDENCE)/'effective-dependencies'/relative
                saved.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(dependency,saved)
                dependency_rows.append({'preserved':str(saved),'current_source':str(current) if current else None,'sha256':hashlib.sha256(dependency.read_bytes()).hexdigest()})
            (Path(SYSIO_EVIDENCE)/(source.name+'.dependencies.json')).write_text(json.dumps(dependency_rows,indent=2)+'\\n')
            sdk_checked.append(source.name)''')]
    for old,new in replacements:
        assert text.count(old)==1,old;text=text.replace(old,new,1)
    # Private-input bookkeeping must identify our copied adapter explicitly;
    # its production Root remains untouched and has no /tmp-source alias.
    alias='str(source.relative_to(root))'
    assert alias in text
    text=text.replace(alias,"('adapter/'+str(source.relative_to(adapter)) if source.is_relative_to(adapter) else str(source.relative_to(root)))")
    text='SYSIO_EVIDENCE='+repr(str(out))+'\n'+text;builder.write_text(text)
    (out/'derived-check-native.py').write_text(text)
    command=['python3','-B',str(builder),'--static-profile','--own-fields','--hle-vblank','--rsx-turns','--fxo-lifetime','--private-input','--private-input-sdk']
    result=subprocess.run(command)
receipt['exit_code']=result.returncode
receipt['native_unchanged']=all(sha(p)==value for p,value in before.items())
rows=[r for p in out.glob('*.dependencies.json') for r in json.loads(p.read_text())]
receipt['effective_dependency_rows']=len(rows)
receipt['effective_preserved_changes']=[r['preserved'] for r in rows if sha(Path(r['preserved']))!=r['sha256']]
receipt['effective_current_changes']=[r['current_source'] for r in rows if r['current_source'] and sha(Path(r['current_source']))!=r['sha256']]
receipt['snapshot_current_changes']=[str(p.relative_to(root)) for p,value in hashes.items() if sha(p)!=value]
receipt['status']='SDK syntax closed; no Native link/run'
(out/'manifest.json').write_text(json.dumps(receipt,indent=2)+'\n')
assert receipt['native_unchanged'] and not receipt['effective_preserved_changes']
raise SystemExit(result.returncode)
