#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'use linux-run.sh rpcs3-spu-group-state' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-spu-group-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib,json,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]); adapter=here.parent; source=adapter/'work/rpcs3'; build=source/'build-emucap'
if not (adapter/'host/emucap_rpcs3_spu_group_state.h').exists():
    raise SystemExit('RED: SPU group GET_STATUS state has no pure typed projection')
sys.dont_write_bytecode=True;sys.path.insert(0,str(adapter/'experimental'))
foreign=importlib.import_module('apply-foreign-idm-hooks')
hooks=importlib.import_module('apply-spu-group-state-hooks')
paths=[source/'rpcs3/Emu/Cell/lv2/sys_spu.cpp',source/'rpcs3/Emu/Cell/lv2/sys_spu.h',
       source/'rpcs3/util/fixed_typemap.hpp',source/'rpcs3/util/typeindices.hpp',source/'rpcs3/stdafx.h',
       build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
# Apply the existing foreign registrar FIRST; this helper must preserve it.
foreign.apply(source,overlay)
tu=overlay/'Emu/Cell/lv2/sys_spu.cpp'; preceding=tu.read_text()
hooks.apply(source,overlay)
patched=tu.read_bytes();hooks.apply(source,overlay);assert tu.read_bytes()==patched
assert hooks.unpatch(tu.read_text())==preceding
assert tu.read_text().index('EMUCAP foreign IDM typed EOF')<tu.read_text().index(hooks.MARKER)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_spu.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M))
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(source/'rpcs3/Emu/Cell/lv2')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
# Full actual TU including foreign registrar and our exact local-type exposure.
subprocess.run([compiler,*flags,'-c',str(tu),'-o',str(out/'sys-spu-native.o')],cwd=build,check=True)
print('actual complete sys_spu.cpp + foreign-first + scalar EOF registrar compile PASS',flush=True)
native=(source/'rpcs3/Emu/Cell/lv2/sys_spu.cpp').read_text()
start=native.index('error_code sys_spu_thread_group_log(');end=native.index('\nerror_code sys_spu_thread_recover_page_fault(',start)
function=native[start:end]
function=hooks.expose(function)
unit=out/'spu-group-state-native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/PPUThread.h"\n'
 '#include "Emu/Cell/lv2/sys_spu.h"\n#include "emucap_rpcs3_spu_group_state.h"\nLOG_CHANNEL(sys_spu);\n'+
 function+hooks.registrar()+'\n#include "'+str(here/'spu_group_state_test.cpp')+'"\n')
subprocess.run([compiler,*flags,'-c',str(adapter/'host/emucap_rpcs3_spu_group_state.cpp'),'-o',str(out/'helper.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(unit),str(out/'helper.o'),'-Wl,--gc-sections','-latomic','-pthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
print('foreign-first preservation/idempotence PASS; read-only SHA256',len(before),'native/cache inputs unchanged')
print('exact native GET_STATUS function SHA256',hashlib.sha256(native[start:end].encode()).hexdigest())
PY
