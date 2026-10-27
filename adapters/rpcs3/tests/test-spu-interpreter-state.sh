#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2;exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-spu-interpreter-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import hashlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:3]);mode=sys.argv[3];adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
paths=[source/'rpcs3/Emu/Cell'/name for name in ('SPUInterpreter.cpp','SPUInterpreter.h','SPUOpcodes.h')]+[build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
text=paths[0].read_text();start=text.index('struct spu_interpreter_t\n{');end=text.index('\n};',start)+3
definition=text[start:end];names=re.findall(r'^\s*IT\s+(\w+);',definition,re.M);assert len(names)==200
fixture='#include "stdafx.h"\n#include "Emu/Cell/SPUOpcodes.h"\n#include <string>\n#include <vector>\ntemplate<typename IT>\n'+definition+'\n'
fixture+='struct NumericFixture {std::vector<std::string> names;std::vector<uint32_t> lut;};\nNumericFixture native_numeric_fixture(){spu_interpreter_t<uint32_t> roles{};NumericFixture result;\n'
for i,name in enumerate(names):fixture+=f'roles.{name}={i+1};result.names.emplace_back("{name}");\n'
fixture+='spu_decoder<spu_interpreter_t<uint32_t>,uint32_t> table(roles);result.lut.assign(table.get_table().begin(),table.get_table().end());return result;}\n'
fixture+='#include "'+str(here/'spu_interpreter_state_test.cpp')+'"\n'
unit=out/'matrix.cpp';unit.write_text(fixture)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/SPUInterpreter.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_spu_interpreter_state.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'matrix')],cwd=build,check=True)
subprocess.run([str(out/'matrix')],check=True)
if mode=='--matrix-only':raise SystemExit(0)
overlay=out/'native';recipe=adapter/'experimental/apply-spu-interpreter-state-hooks.py'
# Compose over a pre-existing change in the same TU; never replace its body.
target=overlay/'rpcs3/Emu/Cell/SPUInterpreter.cpp';target.parent.mkdir(parents=True)
target.write_text('// prior owner overlay retained\n'+text)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert target.read_text().startswith('// prior owner overlay retained\n')
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in overlay.rglob('*') if p.suffix in ('.h','.cpp')}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==v for p,v in snapshots.items()),'SPURT overlay is not idempotent'
native_flags=['-I'+str(overlay/'rpcs3'),'-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(source/'rpcs3/Emu/Cell')]
for key in ('DEFINES','FLAGS','INCLUDES'):native_flags+=shlex.split(settings[key])
native_flags+=['-O1','-UNDEBUG','-fno-lto']
subprocess.run([compiler,*native_flags,'-fsyntax-only',str(target)],cwd=build,check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/header/cache inputs changed'
print('full actual SPUInterpreter.cpp constructor/selector trace/const reader syntax PASS; overlay composition/idempotence and source/header/cache SHA256 unchanged; no actual RT constructor executed',flush=True)
PY
