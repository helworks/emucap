#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-cpu-limits.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$HERE/../host" "$HERE/cpu_limits_test.cpp" "$HERE/../host/emucap_rpcs3_cpu_limits.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ];then exit 0;fi
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.dont_write_bytecode=True
recipe=adapter/'experimental/apply-cpu-limits-hooks.py'
spec=importlib.util.spec_from_file_location('cpu_hooks',recipe);hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
paths=[source/'rpcs3'/relative for relative in hooks.UNITS]+[source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay';prior={}
for relative in hooks.UNITS:
    target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
    original=(source/'rpcs3'/relative).read_bytes()+b'\n// prior independent observer preserved\n';target.write_bytes(original);prior[relative]=original
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshots={r:((overlay/r).read_bytes(),(overlay/r).stat().st_mtime_ns) for r in hooks.UNITS}
for relative,(name,_) in hooks.UNITS.items():
    assert hooks.unpatch((overlay/relative).read_text(),relative).encode()==prior[relative]
    changed=prior[relative].decode().replace('struct '+name+'\n{','struct '+name+'\n{\n int unknown_field;',1)
    try:hooks.patch(changed,relative)
    except SystemExit:pass
    else:raise AssertionError('new native CPU state field admitted')
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all(((overlay/r).read_bytes(),(overlay/r).stat().st_mtime_ns)==s for r,s in snapshots.items())
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
def flags_for(relative):
    anchor='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/'+relative.removeprefix('Emu/')+'.o: '
    assert ninja.count(anchor)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(anchor,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
spu=(source/'rpcs3/Emu/Cell/lv2/sys_spu.cpp').read_text();ppu=(source/'rpcs3/Emu/Cell/PPUThread.cpp').read_text()
limit_decl=hooks.declaration(spu,'spu_limits_t')
# The inline check_busy method instantiates Native IDM startup registrars.
# Keep those operational methods out of the runnable data fixture. The full
# unchanged native class is compiled below, with exact layout assertions.
limit_fields=limit_decl[:limit_decl.index('\n\tspu_limits_t()')].replace('struct spu_limits_t','struct SpuLimitFieldsFixture',1)+'\n};\n'
for relative in hooks.UNITS:
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    if relative.endswith('/sys_spu.cpp'):
        layout=out/'layout.cpp'
        layout.write_text((overlay/relative).read_text()+'\n'+limit_fields+'\nstatic_assert(sizeof(SpuLimitFieldsFixture)==sizeof(::spu_limits_t));\nstatic_assert(alignof(SpuLimitFieldsFixture)==alignof(::spu_limits_t));\n'+''.join('static_assert(offsetof(SpuLimitFieldsFixture,'+name+')==offsetof(::spu_limits_t,'+name+'));\n' for name in ('max_raw','max_spu','mutex')))
        subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(layout)],cwd=build,check=True)
    print('full actual CPU limits defining TU syntax PASS:',relative,flush=True)
unit=out/'native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Utilities/mutex.h"\n#include "util/sysinfo.hpp"\n#include <unistd.h>\n'
    '#define EMUCAP_CPU_LIMITS_NATIVE_TEST\n#include "'+str(here/'cpu_limits_test.cpp')+'"\n'
    'namespace logs {registerer::registerer(channel&) {}}\n'
    'namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}\n'
    'namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}\n'
    'void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native notification");}\n'
    +hooks.declaration(ppu,'disable_precomp_t')+'\n'+limit_fields+'\n'
    'void native_cpu_limits_checks(const c::FrozenBoundary& boundary){\n'
    'disable_precomp_t precomp;SpuLimitFieldsFixture limits;c::View view;c::State baseline,out;std::string error;\n'
    'auto read=[&]{c::detail::read_precomp(&precomp,view);return c::detail::read_spu(&limits,view,error);};\n'
    'check(read()&&c::project(view,boundary,baseline,error)&&!view.disable&&view.max_raw==0&&view.max_spu==6,"actual native defaults");\n'
    'precomp.disable=true;check(read()&&c::project(view,boundary,out,error)&&out!=baseline&&precomp.disable.load(),"actual native precomp atomic retained");precomp.disable=false;\n'
    'limits.max_raw=0x80000001u;check(read()&&view.max_raw==0x80000001u&&c::project(view,boundary,out,error)&&out!=baseline,"actual raw bound high bits");limits.max_raw=0;\n'
    'limits.max_spu=0xffffffffu;check(read()&&view.max_spu==0xffffffffu&&c::project(view,boundary,out,error)&&out!=baseline,"actual SPU bound full bits");limits.max_spu=6;\n'
    'check(limits.mutex.try_lock(),"hold genuine native SPU limit writer");const auto saved=view;check(!c::detail::read_spu(&limits,view,error)&&view.max_spu==saved.max_spu,"busy native mutex fails without publishing");limits.mutex.unlock();\n'
    'check(limits.mutex.try_lock_shared(),"hold genuine native SPU reader");check(read()&&c::project(view,boundary,out,error)&&out==baseline,"real shared read accepted");limits.mutex.unlock_shared();\n'
    'c::detail::read_precomp<disable_precomp_t>(nullptr,view);check(c::detail::read_spu<SpuLimitFieldsFixture>(nullptr,view,error)&&!view.precomp_present&&!view.limits_present&&!view.max_raw&&!view.max_spu,"typed native-field absence resets fields");\n}\n')
subprocess.run([compiler,*flags_for('Emu/Cell/lv2/sys_spu.cpp'),str(unit),str(adapter/'host/emucap_rpcs3_cpu_limits.cpp'),str(source/'Utilities/mutex.cpp'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native')],cwd=build,check=True)
subprocess.run([str(out/'native')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/cache input changed'
print('actual precomp type + source-extracted SPU data fixture with full-native sizeof/align/offset assertions, genuine atomic/mutex and drift mutants PASS; source/cache unchanged; no compiler/SPU service called')
PY
