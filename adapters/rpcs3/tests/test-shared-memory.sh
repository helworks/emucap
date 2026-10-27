#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run inside project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-shared-memory.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -I"$HERE/../host" "$HERE/shared_memory_test.cpp" -o "$OUT/portable"
"$OUT/portable"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);source=here.parent/'work/rpcs3';build=source/'build-emucap'
pin='2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==pin
ninja=(build/'build.ninja').read_text()
block=ninja.split('build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_ppu_thread.cpp.o: ',1)[1].split('\n\n',1)[0]
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',block,re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
constructors=[]
for file,start,end in [('sys_mmapper.cpp','lv2_memory::lv2_memory(u32 size,','\nlv2_memory::lv2_memory(utils::serial&'),('sys_memory.cpp','lv2_memory_container::lv2_memory_container(u32 size,','\nlv2_memory_container::lv2_memory_container(utils::serial&')]:
    text=(source/'rpcs3/Emu/Cell/lv2'/file).read_text();body=text[text.index(start):text.index(end,text.index(start))]
    constructors.append(body);print(file,'constructor SHA256',hashlib.sha256(body.encode()).hexdigest())
unit=out/'native.cpp'
unit.write_text('#define EMUCAP_SHARED_NATIVE_TEST 1\n#include "stdafx.h"\n#include "Emu/Cell/lv2/sys_memory.h"\n#include "Emu/Cell/lv2/sys_mmapper.h"\nnamespace id_manager { thread_local u32 g_id=0; }\nnamespace logs { registerer::registerer(channel&) {} }\n'+ '\n'.join(constructors)+'\n#include "'+str(here/'shared_memory_test.cpp')+'"\n')
args=[compiler]
for key in ('DEFINES','FLAGS','INCLUDES'):args+=shlex.split(settings[key])
args+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections','-I'+str(here.parent/'host'),str(unit),'-Wl,--gc-sections','-latomic','-o',str(out/'native')]
subprocess.run(args,cwd=build,check=True);subprocess.run([str(out/'native')],check=True)
print('actual native empty memory/container runtime plus all typed backing branches compiled')
PY
