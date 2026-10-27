#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run inside project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-foreign-idm.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,json,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
helper=adapter/'host/emucap_rpcs3_foreign_idm.h'
if not helper.exists(): raise SystemExit('RED: foreign IDM helper not implemented')
sys.path.insert(0,str(adapter/'experimental'))
sys.dont_write_bytecode=True
import importlib
hooks=importlib.import_module('apply-foreign-idm-hooks')
paths=[source/'rpcs3/util/fixed_typemap.hpp',source/'rpcs3/util/typeindices.hpp',source/'rpcs3/Emu/IdManager.h',
       source/'rpcs3/stdafx.h',build/'build.ninja',build/'CMakeCache.txt']
paths += [source/'rpcs3'/relative for relative in hooks.GROUPS]
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
subprocess.run(['python3',str(adapter/'experimental/apply-foreign-idm-hooks.py'),str(source),str(out/'overlay')],check=True)
overlay_before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in (out/'overlay').rglob('*') if p.is_file()}
subprocess.run(['python3',str(adapter/'experimental/apply-foreign-idm-hooks.py'),str(source),str(out/'overlay')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in overlay_before.items())
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/lv2/sys_ppu_thread.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
flags=['-I'+str(out/'overlay'),'-I'+str(adapter/'host')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
native=(source/'rpcs3/Emu/Cell/Modules/sys_heap.cpp').read_text()
start=native.index('struct HeapInfo\n{');i=native.index('{',start)+1;depth=1
while depth:depth+=(native[i]=='{')-(native[i]=='}');i+=1
definition=native[start:i]+';\n'
unit=out/'foreign-idm-native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n'+definition+hooks.registrar(['HeapInfo'])+
                '#include "'+str(here/'foreign_idm_test.cpp')+'"\n')
subprocess.run([compiler,*flags,'-c',str(adapter/'host/emucap_rpcs3_foreign_idm.cpp'),'-o',str(out/'helper.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(unit),str(out/'helper.o'),'-Wl,--gc-sections','-latomic','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
# This inventory is evidence supplied by parent; compare the compiled helper's
# actual list and generated registrar list with those 36 native initialized IDs.
root=adapter.parents[2]
inventory=json.loads((root/'evidence/continuation-linux/rpcs3-native-fxo-coverage-1/kernel-words/1.json').read_text())['id_map_types']
core={'id_manager::id_map<'+s+'>' for s in ('lv2_obj','named_thread<ppu_thread>','named_thread<spu_thread>','lv2_memory_container','ppu_thread')}
expected=set(inventory)-core
compiled=subprocess.check_output([str(out/'test'),'--list-families'],text=True).splitlines()
emitted={'id_manager::id_map<'+t+'>' for types in hooks.GROUPS.values() for t in types}
assert len(inventory)==36 and len(expected)==len(compiled)==len(emitted)==31
assert expected==set(compiled)==emitted
print('actual inventory closure: 36 initialized = 5 delegated + 31 exact typed foreign families PASS')
# Compile the actual EOF registration body emitted for a hidden type, separately
# from its native object test. No original module/service function is compiled.
registration=out/'registration.cpp'
registration.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n'+definition+hooks.registrar(['HeapInfo']))
subprocess.run([compiler,*flags,'-c',str(registration),'-o',str(out/'registration.o')],cwd=build,check=True)
# Compare actual native descriptor/container sizeof+align with/without accessor.
layout=out/'layout.cpp'
layout.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include <iostream>\n'
 'namespace logs { registerer::registerer(channel&) {} }\n'
 'int main(){using I=std::remove_cvref_t<decltype((*g_fxo->begin()).first)>;'
 'std::cout<<sizeof(I)<<" "<<alignof(I)<<" "<<sizeof(*g_fxo)<<" "<<alignof(decltype(g_fixed_typemap))<<"\\n";}\n')
layouts=[]
for mode in ('baseline','overlay'):
    args=flags if mode=='overlay' else flags[1:]
    binary=out/('layout-'+mode)
    subprocess.run([compiler,*args,str(layout),'-Wl,--gc-sections','-latomic','-o',str(binary)],cwd=build,check=True)
    layouts.append(subprocess.check_output([str(binary)],text=True))
assert layouts[0]==layouts[1]
print('actual native layout unchanged (descriptor size/align, FXO size/align):',layouts[0].strip())
for relative in ('Emu/Cell/Modules/sys_heap.cpp','Emu/Cell/lv2/sys_io.cpp'):
    original=source/'rpcs3'/relative
    subprocess.run([compiler,*flags,'-I'+str(original.parent),'-fsyntax-only',str(out/'overlay'/relative)],cwd=build,check=True)
    print('actual complete defining-TU + EOF registrar native compile PASS:',relative)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
print('read-only source/header/cache SHA256 preserved:',len(before),'files; overlay idempotence PASS')
print('actual hidden HeapInfo definition SHA256',hashlib.sha256(definition.encode()).hexdigest())
print('native cached ABI flags / exact pin 2d103407f8715a4feff64012bd2d195878965822')
PY
