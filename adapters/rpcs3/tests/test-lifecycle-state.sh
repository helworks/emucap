#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-lifecycle-state' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-lifecycle-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.path.insert(0,str(adapter/'experimental'))
paths=[source/'rpcs3/Emu/Cell/PPUThread.cpp',source/'rpcs3/Emu/Cell/SPUThread.cpp',source/'rpcs3/Emu/Cell/lv2/sys_fs.cpp',
       source/'rpcs3/Emu/Cell/lv2/sys_fs.h',source/'rpcs3/Emu/Cell/lv2/sys_memory.cpp',source/'rpcs3/Emu/Cell/lv2/sys_memory.h',
       source/'rpcs3/Emu/Cell/SPUThread.h',source/'rpcs3/util/fixed_typemap.hpp',source/'rpcs3/stdafx.h',
       source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
subprocess.run(['python3',str(adapter/'experimental/apply-foreign-idm-hooks.py'),str(source),str(overlay)],check=True)
recipe=adapter/'experimental/apply-lifecycle-state-hooks.py';sys.dont_write_bytecode=True
spec=importlib.util.spec_from_file_location('lifecycle_recipe',recipe);module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
prior={}
for relative,_,_ in module.SPECS:
    target=overlay/relative;original=source/'rpcs3'/relative
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists():target.write_bytes(original.read_bytes()+b'\n// preserve prior EOF observer\n')
    prior[relative]=target.read_bytes()
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
for relative,native,definition in module.SPECS:
    target=overlay/relative
    composed=target.read_bytes().decode()
    if native=='save_lv2_tag':
        # A versioned serializer frame now precedes the unchanged Native body.
        # Recover exactly the old method/include before checking all other
        # prior bytes, including previous foreign EOF observers.
        spec2=importlib.util.spec_from_file_location('fxo_outer',adapter/'experimental/apply-fxo-lifetime-hooks.py')
        outer=importlib.util.module_from_spec(spec2);spec2.loader.exec_module(outer)
        newline='\r\n' if b'\r\n' in prior[relative] else '\n'
        signature='void ppu_thread::save(utils::serial& ar)'+newline+'{'+newline
        def span(text):
            code=outer.code_only(text);start=code.index(signature);begin=start+len(signature);depth=1;end=begin
            while depth:
                depth+=(code[end]=='{')-(code[end]=='}');end+=1
            return start,end
        before_text=prior[relative].decode();old_start,old_end=span(before_text);new_start,new_end=span(composed)
        _,old_info=outer.wrap_outer_root(before_text,signature,'ppu_thread::save.lifecycle_tag_v1')
        _,new_info=outer.wrap_outer_root(composed,signature,'ppu_thread::save.lifecycle_tag_v1')
        assert old_info['body_sha256']==new_info['body_sha256'],'serializer body changed'
        composed=composed[:new_start]+before_text[old_start:old_end]+composed[new_end:]
        composed=composed.replace('#include \"stdafx.h\"'+newline+'#include \"native_fxo_lifetime.h\"'+newline,
                                  '#include \"stdafx.h\"'+newline,1)
    assert composed.encode().startswith(prior[relative]),'prior native body/registrar lost'
    target.write_bytes(target.read_bytes()+b'\n// preserve subsequent EOF observer too\n')
    if definition:
        changed=prior[relative].decode().replace(definition,definition.replace('\n{','\n{\n\tu64 unknown_guest_field;',1))
        try:module.patch(changed,native,definition)
        except SystemExit:pass
        else:raise AssertionError('native lifecycle type drift admitted')
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in [*(overlay/r for r,_,_ in module.SPECS),overlay/'lifecycle-state-manifest.json']}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshots.items()),'non-idempotent lifecycle overlay'
print('three exact lifecycle shape/descriptor observers; prior foreign EOF and subsequent content preserved; idempotent',flush=True)
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
def flags_for(relative):
    target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/'+relative.removeprefix('Emu/')+'.o: '
    assert ninja.count(target)==1,target
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(adapter/'experimental'),'-I'+str((source/'rpcs3'/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
def native_definition(relative,name):
    text=(source/'rpcs3'/relative).read_text();start=text.index('struct '+name+'\n{');end=text.index('\n};',start)+3
    return text[start:end]
memory=(source/'rpcs3/Emu/Cell/lv2/sys_memory.cpp').read_text()
start=memory.index('lv2_memory_container::lv2_memory_container(u32 size,')
constructor=memory[start:memory.index('\nlv2_memory_container::lv2_memory_container(utils::serial&',start)]
unit=out/'native-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/SPUThread.h"\n'
                '#include "Emu/Cell/lv2/sys_fs.h"\n#include "Emu/Cell/lv2/sys_memory.h"\n'+
                'DECLARE(spu_thread::g_raw_spu_ctr){};\nDECLARE(spu_thread::g_raw_spu_id){};\n'+
                native_definition('Emu/Cell/PPUThread.cpp','save_lv2_tag')+'\n'+
                native_definition('Emu/Cell/SPUThread.cpp','raw_spu_cleanup')+'\n'+constructor+
                ''.join(module.body(native) for _,native,_ in module.SPECS)+
                '\n#include "'+str(here/'lifecycle_state_test.cpp')+'"\n')
flags=flags_for('Emu/Cell/lv2/sys_fs.cpp')
common=[]
for name,source_path in [('helper',adapter/'host/emucap_rpcs3_lifecycle_state.cpp'),('mutex',source/'Utilities/mutex.cpp')]:
    obj=out/(name+'.o')
    subprocess.run([compiler,*flags,'-c',str(source_path),'-o',str(obj)],cwd=build,check=True);common.append(str(obj))
subprocess.run([compiler,*flags,str(unit),*common,
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
missing_text=unit.read_text()
for _,native,_ in module.SPECS:
    start=missing_text.index('[[maybe_unused]] const bool emucap_lifecycle_'+native+'_registered=[] {')
    end=missing_text.index('\n}();',start)+5
    missing_text=missing_text[:start]+missing_text[end:]
for name in ('read_save_lv2_tag','read_raw_spu_cleanup'):
    missing_text=missing_text.replace('\nbool '+name+'(','\n[[maybe_unused]] bool '+name+'(')
missing=out/'missing-providers.cpp';missing.write_text(missing_text)
subprocess.run([compiler,*flags,str(missing),*common,'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'missing-providers')],cwd=build,check=True)
subprocess.run(['env','EMUCAP_TEST_MISSING_LIFECYCLE_PROVIDERS=1',str(out/'missing-providers')],check=True)
for relative,_,_ in module.SPECS:
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('full actual lifecycle defining TU compile PASS:',relative,flush=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/cache input changed'
print('native pin',module.PIN)
print('native/cache SHA256 unchanged; /tmp-only products; no wall timeout, native lifecycle/service, Ninja or cache write; PASS')
PY
