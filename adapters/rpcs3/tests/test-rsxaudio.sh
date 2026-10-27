#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through linux-run.sh rpcs3-rsxaudio' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-rsxaudio.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
paths=[source/'rpcs3/Emu/Cell/lv2/sys_rsxaudio.h',source/'rpcs3/Emu/Cell/lv2/sys_rsxaudio.cpp',
       source/'Utilities/transactional_storage.h',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay';recipe=adapter/'experimental/apply-rsxaudio-hooks.py'
if recipe.exists():subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_rsxaudio.cpp.o: '
assert ninja.count(target)==1
block=ninja.split(target,1)[1].split('\n\n',1)[0]
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
flags=['-I'+str(overlay/'rpcs3'),'-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(source/'rpcs3/Emu/Cell/lv2')]
for k in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[k])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
flags+=['-I'+str(out)]
cpp=adapter/'host/emucap_rpcs3_rsxaudio.cpp'
admission=[]
if recipe.exists():
    snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in overlay.rglob('*') if p.is_file()}
    subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
    assert all((p.read_bytes(),p.stat().st_mtime_ns)==v for p,v in snapshots.items()),'RSXaudio overlay reapply changed input'
    subprocess.run([compiler,*flags,'-c',str(cpp),'-o',str(out/'native.o')],cwd=build,check=True)
    subprocess.run([compiler,*flags,'-fsyntax-only',str(overlay/'rpcs3/Emu/Cell/lv2/sys_rsxaudio.cpp')],cwd=build,check=True)
    patched=(overlay/'rpcs3/Emu/Cell/lv2/sys_rsxaudio.cpp').read_text()
    original=(source/'rpcs3/Emu/Cell/lv2/sys_rsxaudio.cpp').read_text()
    guard='\n\tif (emucap_rpcs3::audio_device::no_audio_profile()) return CELL_ENOSYS;'
    names=re.findall(r'^error_code (sys_rsxaudio_\w+)\([^\n]*\)\n\{',patched,re.M)
    assert len(names)==10
    for name in names:
        signature=re.search(r'^error_code '+name+r'\([^\n]*\)\n\{',patched,re.M).group(0)
        assert patched[patched.index(signature)+len(signature):].startswith(guard),'guard is not first operation'
        admission.append('std::uint32_t admission_'+name+'(){'+guard+'\n++admission_mutations;return CELL_OK;}')
    admission.append('void check_admission_guards(){private_no_audio=true;')
    for name in names:admission.append('check(admission_'+name+'()==CELL_ENOSYS,"NoAudio '+name+' rejects before mutation");')
    admission.append('check(admission_mutations==0,"NoAudio direct syscalls did not touch native bodies");private_no_audio=false;')
    for name in names:admission.append('check(admission_'+name+'()==CELL_OK,"legacy '+name+' reaches native body");')
    admission.append('check(admission_mutations==10,"all legacy direct syscall bodies preserved");private_no_audio=true;}')
else:admission=['void check_admission_guards(){}']
(out/'rsxaudio-admission.inc').write_text('\n'.join(admission)+'\n')
subprocess.run([compiler,*flags,'-DEMUCAP_RSXAUDIO_COMPONENT_TEST=1','-c',str(cpp),'-o',str(out/'project.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(here/'rsxaudio_test.cpp'),str(out/'project.o'),'-Wl,--gc-sections','-latomic','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==v for p,v in before.items()),'native cache/header mutated'
print('actual native RSXaudio headers/accessor compilation + typed projection PASS; cache/core/bridge untouched')
PY
