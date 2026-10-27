#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-pad-info.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
paths=[source/'rpcs3/Emu/Cell/Modules/cellPad.h',source/'rpcs3/Input/pad_thread.h',source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
ninja=(build/'build.ninja').read_text();anchor='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/cellPad.cpp.o: '
assert ninja.count(anchor)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(anchor,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,*flags,str(here/'pad_info_test.cpp'),str(adapter/'host/emucap_rpcs3_pad_info.cpp'),str(source/'Utilities/mutex.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native')],cwd=build,check=True)
subprocess.run([str(out/'native')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/cache input changed'
print('actual pad_info fields and genuine shared pad mutex verified; native/cache unchanged; no pad service/serializer/worker executed')
PY
