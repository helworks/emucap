#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-small-metadata.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -I"$HERE/../host" -I"$HERE/../../_common" \
  "$HERE/small_metadata_test.cpp" "$HERE/../host/emucap_rpcs3_small_metadata.cpp" -o "$OUT/test"
"$OUT/test"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
overlay=out/'overlay'
subprocess.run(['python3',str(adapter/'experimental/apply-foreign-idm-hooks.py'),str(source),str(overlay)],check=True)
trophy=overlay/'Emu/Cell/Modules/sceNpTrophy.cpp';prior=trophy.read_bytes()
recipe=adapter/'experimental/apply-small-metadata-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert trophy.read_bytes().startswith(prior),'foreign trophy registrar lost'
units=['cellGameExec','cellSysutilNpEula','sceNpTrophy']
snapshots={n:(overlay/f'Emu/Cell/Modules/{n}.cpp').read_bytes() for n in units}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((overlay/f'Emu/Cell/Modules/{n}.cpp').read_bytes()==data for n,data in snapshots.items())
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
for name in units:
    original=source/f'rpcs3/Emu/Cell/Modules/{name}.cpp';before=hashlib.sha256(original.read_bytes()).hexdigest()
    target=f'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/{name}.cpp.o: '
    assert ninja.count(target)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(original.parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    subprocess.run([compiler,*flags,'-fno-lto','-fsyntax-only',str(overlay/f'Emu/Cell/Modules/{name}.cpp')],cwd=build,check=True)
    assert hashlib.sha256(original.read_bytes()).hexdigest()==before,'native source mutated'
print('all three complete actual native metadata TUs compile; foreign EOF preserved; overlay idempotent; native source unchanged')
PY
