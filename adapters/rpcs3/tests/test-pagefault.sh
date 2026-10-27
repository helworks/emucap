#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-pagefault' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-pagefault.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
pin='2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==pin
paths=[build/'build.ninja',build/'CMakeCache.txt',source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',
       source/'rpcs3/Emu/Cell/lv2/sys_mmapper.h',source/'rpcs3/Emu/Cell/lv2/sys_event.h',
       source/'rpcs3/Emu/Cell/lv2/sys_event.cpp']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_mmapper.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
text=(source/'rpcs3/Emu/Cell/lv2/sys_event.cpp').read_text()
start=text.index('lv2_event_queue::lv2_event_queue(u32 protocol,')
ctor=text[start:text.index('\nlv2_event_queue::lv2_event_queue(utils::serial&',start)]
unit=out/'native-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/lv2/sys_event.h"\n'
                'namespace id_manager { thread_local u32 g_id=0; }\n'+ctor+
                '\n#include "'+str(here/'pagefault_test.cpp')+'"\n')
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_pagefault.cpp'),
                str(source/'Utilities/mutex.cpp'),'-Wl,--gc-sections','-latomic','-lpthread',
                '-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True,timeout=30)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native source/cache changed'
print('actual native pagefault aggregates + native shared_mutex; cached compiler flags; pin',pin)
print('native/cache SHA256 unchanged; all build outputs in temporary directory; PASS')
PY
