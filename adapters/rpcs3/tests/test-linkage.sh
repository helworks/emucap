#!/bin/bash
set -euo pipefail
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/emucap-rpcs3-linkage.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);source=here.parent/'work/rpcs3';build=source/'build-emucap'
pin='2d103407f8715a4feff64012bd2d195878965822'
assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==pin
# The actual type is TU-local, not public-header declared. Extract its exact
# complete native definition, without compiling/calling module services.
module=(source/'rpcs3/Emu/Cell/PPUModule.cpp').read_text()
start=module.index('struct ppu_linkage_info\n{');begin=module.index('{',start);end=begin+1;depth=1
while depth:
 depth+=(module[end]=='{')-(module[end]=='}');end+=1
native_definition=module[start:end]+';\n'
unit=out/'native-linkage.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/Cell/PPUModule.h"\n'
 '#include "Utilities/mutex.h"\n#include <set>\n#include <map>\n'+native_definition+
 '#include "'+str(here/'linkage_test.cpp')+'"\n')
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_ppu_thread.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True);args=[compiler]
for name in ('DEFINES','FLAGS','INCLUDES'):args+=shlex.split(settings[name])
args+=['-O1','-fno-lto','-ffunction-sections','-fdata-sections','-I'+str(here.parent/'host'),str(unit),
       '-Wl,--gc-sections','-latomic','-o',str(out/'linkage-test')]
result=subprocess.run(args,cwd=build)
if result.returncode:raise SystemExit(result.returncode)
result=subprocess.run([str(out/'linkage-test')])
if result.returncode:raise SystemExit(result.returncode)
print('actual linkage native definition SHA256',hashlib.sha256(native_definition.encode()).hexdigest())
print('actual PPUModule.h SHA256',hashlib.sha256((source/'rpcs3/Emu/Cell/PPUModule.h').read_bytes()).hexdigest())
print('native cached ABI flags / pin',pin)
PY
