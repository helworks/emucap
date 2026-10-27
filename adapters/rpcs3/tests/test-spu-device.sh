#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through linux-run.sh rpcs3-spu-device' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-spu-device.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]); adapter=here.parent; source=adapter/'work/rpcs3'; build=source/'build-emucap'
paths=[source/'rpcs3/Emu/Cell/SPUThread.h',source/'rpcs3/Emu/Cell/SPUThread.cpp',
       source/'rpcs3/Emu/Cell/MFC.h',source/'rpcs3/util/atomic.hpp',build/'build.ninja',adapter/'host/emucap_rpcs3_cpu.h']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
subprocess.run(['python3',str(adapter/'experimental/apply-spu-device-hooks.py'),str(source),str(overlay)],check=True)
ninja=(build/'build.ninja').read_text()
target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/SPUThread.cpp.o: '
assert ninja.count(target)==1
block=ninja.split(target,1)[1].split('\n\n',1)[0]
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(source/'rpcs3/Emu/Cell')]
for key in ('DEFINES','FLAGS','INCLUDES'): flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
cpp=adapter/'host/emucap_rpcs3_spu_device.cpp'
constructors=[]
for file,start,end in [('sys_event.cpp','lv2_event_queue::lv2_event_queue(u32 protocol,','\nlv2_event_queue::lv2_event_queue(utils::serial&'),
                       ('sys_interrupt.cpp','lv2_int_tag::lv2_int_tag() noexcept','\nlv2_int_tag::lv2_int_tag(utils::serial&')]:
    text=(source/'rpcs3/Emu/Cell/lv2'/file).read_text()
    body=text[text.index(start):text.index(end,text.index(start))]
    constructors.append(body)
    print('exact native',file,'constructor SHA256',hashlib.sha256(body.encode()).hexdigest(),flush=True)
unit=out/'spu-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/Cell/lv2/sys_spu.h"\n'
                '#include "Emu/Cell/lv2/sys_event.h"\n#include "Emu/Cell/lv2/sys_interrupt.h"\n'+
                '\n'.join(constructors)+'\n#include "'+str(here/'spu_device_test.cpp')+'"\n')
subprocess.run([compiler,*flags,'-c',str(cpp),'-o',str(out/'spu-native.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,'-DEMUCAP_SPU_DEVICE_COMPONENT_TEST=1','-c',str(cpp),'-o',str(out/'spu-project.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(unit),str(out/'spu-project.o'),'-Wl,--gc-sections',
                '-latomic','-o',str(out/'spu-test')],cwd=build,check=True)
subprocess.run([str(out/'spu-test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
for p,h in before.items(): print('read-only SHA256',p.name,h)
print('actual native SPU headers/accessor compile + native aggregate runtime + local link PASS; no Ninja/cache writes')
PY
