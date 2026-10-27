#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-vm-globals.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -I"$HERE/../host" -I"$HERE/../../_common" \
  "$HERE/vm_globals_test.cpp" "$HERE/../host/emucap_rpcs3_vm_globals.cpp" -o "$OUT/test"
"$OUT/test"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
paths=[source/'rpcs3/Emu/Cell/lv2/sys_memory.cpp',source/'rpcs3/Emu/Cell/lv2/sys_vm.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
subprocess.run(['python3',str(adapter/'experimental/apply-foreign-idm-hooks.py'),str(source),str(overlay)],check=True)
vm=overlay/'Emu/Cell/lv2/sys_vm.cpp'
foreign=vm.read_bytes()
recipe=adapter/'experimental/apply-vm-globals-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert vm.read_bytes().startswith(foreign),'foreign typed EOF registrar lost'
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in overlay.rglob('*') if p.is_file() and p.suffix=='.cpp'}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshots.items()),'non-idempotent TU overlay'
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
for name in ['sys_memory','sys_vm']:
    target=f'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/{name}.cpp.o: '
    assert ninja.count(target)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M))
    assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(adapter/'../../_common'),'-I'+str(source/'rpcs3/Emu/Cell/lv2')]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    subprocess.run([compiler,*flags,'-fno-lto','-fsyntax-only',str(overlay/f'Emu/Cell/lv2/{name}.cpp')],cwd=build,check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/cache input changed'
print('both actual native VM defining TUs compile; foreign EOF preserved; overlay idempotent; native/cache inputs unchanged')
PY
