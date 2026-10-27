#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-npdrm-keys.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_fs.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,*flags,str(here/'npdrm_keys_test.cpp'),str(adapter/'host/emucap_rpcs3_npdrm_keys.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
print('actual native keyring compile and capture PASS; no key bytes logged')
PY
