#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through linux-run.sh rpcs3-shared-memory-native' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-shared-memory-native.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]); adapter=here.parent
source=adapter/'work/rpcs3'; build=source/'build-emucap'
pin='2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==pin
paths=[build/'build.ninja',adapter/'host/emucap_rpcs3_shared_memory.h',
       source/'rpcs3/util/vm_native.cpp',source/'rpcs3/util/vm.hpp',
       source/'rpcs3/Emu/Cell/lv2/sys_memory.cpp',source/'rpcs3/Emu/Cell/lv2/sys_memory.h',
       source/'rpcs3/Emu/Cell/lv2/sys_mmapper.cpp',source/'rpcs3/Emu/Cell/lv2/sys_mmapper.h']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
ninja=(build/'build.ninja').read_text()
target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/__/util/vm_native.cpp.o: '
assert ninja.count(target)==1
block=ninja.split(target,1)[1].split('\n\n',1)[0]
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
flags=[]
for key in ('DEFINES','FLAGS','INCLUDES'): flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections','-I'+str(adapter/'host')]
constructors=[]
for file,start,end in [('sys_mmapper.cpp','lv2_memory::lv2_memory(u32 size,','\nlv2_memory::lv2_memory(utils::serial&'),
                       ('sys_memory.cpp','lv2_memory_container::lv2_memory_container(u32 size,','\nlv2_memory_container::lv2_memory_container(utils::serial&')]:
    text=(source/'rpcs3/Emu/Cell/lv2'/file).read_text(); body=text[text.index(start):text.index(end,text.index(start))]
    constructors.append(body);print(file,'exact constructor SHA256',hashlib.sha256(body.encode()).hexdigest(),flush=True)
unit=out/'native-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/Cell/lv2/sys_memory.h"\n#include "Emu/Cell/lv2/sys_mmapper.h"\n'
                'namespace id_manager { thread_local u32 g_id=0; }\n'+ '\n'.join(constructors)+
                '\n#include "'+str(here/'shared_memory_native_test.cpp')+'"\n')
native_obj=out/'vm-native.o'
subprocess.run([compiler,*flags,'-c',str(source/'rpcs3/util/vm_native.cpp'),'-o',str(native_obj)],cwd=build,check=True)
executable=out/'shared-memory-native'
args=[compiler,*flags,str(unit),str(native_obj),'-fuse-ld=lld','-Wl,--gc-sections',
      '-Wl,--wrap=mmap','-Wl,--wrap=munmap','-Wl,--wrap=_ZN5utils3shm8map_selfENS_10protectionE',
      '-latomic','-lpthread','-o',str(executable)]
result=subprocess.run(args,cwd=build)
if result.returncode: raise SystemExit(result.returncode)
subprocess.run([str(executable)],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
print('native pin',pin)
for p,h in before.items(): print('read-only SHA256',p.name,h)
print('exact native vm_native.cpp + exact LV2 constructors + gc-sections; no Ninja/cache writes; PASS')
PY
