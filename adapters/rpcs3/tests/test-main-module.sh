#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-rpcs3-main-module.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:])
source=here.parent/'work/rpcs3'
build=source/'build-emucap'
pin='2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==pin
ninja=(build/'build.ninja').read_text()
target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_ppu_thread.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M))
assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
args=[compiler]
for name in ('DEFINES','FLAGS','INCLUDES'):args+=shlex.split(settings[name])
args+=['-O1','-fno-lto','-ffunction-sections','-fdata-sections','-I'+str(here.parent/'host'), '-I'+str(here.parent/'experimental'),
       str(here/'main_module_test.cpp'),'-Wl,--gc-sections','-latomic','-o',str(out/'main-module-test')]
result=subprocess.run(args,cwd=build)
if result.returncode:raise SystemExit(result.returncode)
result=subprocess.run([str(out/'main-module-test')])
if result.returncode:raise SystemExit(result.returncode)
print('Main module actual native headers / cached ABI flags / pin',pin)
for rel in ['rpcs3/Emu/Cell/lv2/sys_prx.h','rpcs3/Emu/Cell/PPUAnalyser.h']:
 print('native header SHA256',rel,hashlib.sha256((source/rel).read_bytes()).hexdigest())
PY
