#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-hle-boot-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$HERE/../host" "$HERE/hle_boot_state_test.cpp" "$HERE/../host/emucap_rpcs3_hle_boot_state.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ];then exit 0;fi
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.dont_write_bytecode=True
recipe=adapter/'experimental/apply-hle-boot-state-hooks.py'
spec=importlib.util.spec_from_file_location('hle_hooks',recipe);hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
paths=[source/'rpcs3'/hooks.REL,source/'rpcs3/Emu/savestate_utils.hpp',source/'rpcs3/Emu/savestate_utils.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay';target=overlay/hooks.REL;target.parent.mkdir(parents=True)
prior=paths[0].read_bytes()+b'\n// prior independent EOF observer preserved\n';target.write_bytes(prior)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert hooks.unpatch(target.read_text()).encode()==prior
snapshot=target.read_bytes(),target.stat().st_mtime_ns
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert (target.read_bytes(),target.stat().st_mtime_ns)==snapshot
for mutation in ('int unknown_field;', 'bool unknown_field;'):
    changed=prior.decode().replace('\tstruct hle_vars_save\n\t{','\tstruct hle_vars_save\n\t{\n'+mutation,1)
    try:hooks.patch(changed)
    except SystemExit:pass
    else:raise AssertionError('changed native marker accepted')
ninja=(build/'build.ninja').read_text();anchor='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/PPUModule.cpp.o: '
assert ninja.count(anchor)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(anchor,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/hooks.REL).parent)]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,*flags,'-fsyntax-only',str(target)],cwd=build,check=True)
print('full actual PPUModule.cpp overlay syntax PASS',flush=True)
unit=out/'native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/Cell/PPUModule.h"\n#include "Emu/savestate_utils.hpp"\n'
    '#define EMUCAP_HLE_BOOT_NATIVE_TEST\n#include "'+str(here/'hle_boot_state_test.cpp')+'"\n'
    'namespace logs {registerer::registerer(channel&) {}}\n'
    'void expose_actual_marker(){\n'+hooks.declaration(prior.decode())+'\n'
    'static_assert(sizeof(h::marker::ExposeLocalType<hle_vars_save>)>0);\n}\n'
    'void native_hle_checks(){\n'
    'using Marker=typename decltype(expose_type(h::marker::Tag{}))::type;\n'
    'static_assert(std::is_empty_v<Marker>);Marker marker;hle_locks_t locks;h::View view;\n'
    'h::detail::read_locks(&locks,view);h::detail::read_marker(&marker,view);\n'
    'check(view.locks_present&&view.variables_marker_present&&view.lock_value==0,"actual native initial state");\n'
    'for(const auto value:{int64_t{1},int64_t{-1},int64_t{-2},INT64_MAX,INT64_MIN}){\n'
    'locks.lock_val=value;h::detail::read_locks(&locks,view);check(view.lock_value==value&&locks.lock_val.load()==value,"actual native signed atomic read unchanged");}\n'
    'h::detail::read_locks<hle_locks_t>(nullptr,view);h::detail::read_marker<Marker>(nullptr,view);\n'
    'check(!view.locks_present&&!view.variables_marker_present&&view.lock_value==0,"typed native absence resets view");\n}\n')
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_hle_boot_state.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native')],cwd=build,check=True)
subprocess.run([str(out/'native')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/cache input changed'
print('full actual PPUModule.cpp + actual signed atomic/local marker checks PASS; native/cache unchanged; no HLE serializer invoked')
PY
