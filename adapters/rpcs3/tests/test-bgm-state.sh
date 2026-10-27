#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-bgm-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/cellSysutil.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,*flags,str(here/'bgm_state_test.cpp'),str(adapter/'host/emucap_rpcs3_bgm_state.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
overlay=out/'overlay';original=source/'rpcs3/Emu/Cell/Modules/cellSysutil.cpp'
subprocess.run(['python3',str(adapter/'experimental/apply-sysutil-hooks.py'),str(source),str(overlay)],check=True)
patched=overlay/'Emu/Cell/Modules/cellSysutil.cpp';sysutil=patched.read_bytes()
recipe=adapter/'experimental/apply-bgm-state-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert patched.read_bytes().startswith(sysutil),'existing sysutil guard/capture lost'
snapshot=(patched.read_bytes(),patched.stat().st_mtime_ns)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert (patched.read_bytes(),patched.stat().st_mtime_ns)==snapshot,'non-idempotent BGM overlay'
subprocess.run([compiler,'-I'+str(overlay),'-I'+str(original.parent),*flags,'-fsyntax-only',str(patched)],cwd=build,check=True)
print('native BGM fields and full overlaid cellSysutil TU compile; sysutil guard preserved; overlay idempotent')
PY
