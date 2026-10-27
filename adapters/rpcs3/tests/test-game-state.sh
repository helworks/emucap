#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-game-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -I"$HERE/../host" -I"$HERE/../../_common" \
  "$HERE/game_state_test.cpp" "$HERE/../host/emucap_rpcs3_game_state.cpp" -o "$OUT/test"
"$OUT/test"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
original=source/'rpcs3/Emu/Cell/lv2/sys_game.cpp';before=hashlib.sha256(original.read_bytes()).hexdigest()
overlay=out/'overlay';recipe=adapter/'experimental/apply-game-state-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
patched=overlay/'Emu/Cell/lv2/sys_game.cpp';snapshot=(patched.read_bytes(),patched.stat().st_mtime_ns)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert (patched.read_bytes(),patched.stat().st_mtime_ns)==snapshot,'non-idempotent game state overlay'
target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_game.cpp.o: '
ninja=(build/'build.ninja').read_text();assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(original.parent)]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
subprocess.run([compiler,*flags,'-fno-lto','-fsyntax-only',str(patched)],cwd=build,check=True)
assert hashlib.sha256(original.read_bytes()).hexdigest()==before,'native source mutated'
print('full actual sys_game TU compiles; original object layout and native source preserved; overlay idempotent')
PY
