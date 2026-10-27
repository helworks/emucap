#!/bin/bash
set -euo pipefail
ulimit -c 0
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh boot-tags' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-boot-tags.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -I"$HERE/../host" "$HERE/boot_tags_test.cpp" "$HERE/../host/emucap_rpcs3_boot_tags.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ];then exit 0;fi
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.dont_write_bytecode=True
recipe=adapter/'experimental/apply-boot-tags-hooks.py'
spec=importlib.util.spec_from_file_location('boot_hooks',recipe);hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
paths=[source/'rpcs3'/relative for relative in hooks.UNITS]
paths += [source/'rpcs3/Emu/System.h',source/'rpcs3/Emu/Cell/PPUThread.h',source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',
          source/'rpcs3/util/fixed_typemap.hpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay';prior={}
for relative in hooks.UNITS:
    target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
    # Model Cicero's existing method/body/EOF overlay additions without ever
    # modifying or reapplying his scripts to shared source/cache/Core files.
    previous=(source/'rpcs3'/relative).read_bytes()+b'\n// Cicero prior EOF observer preserved\n'
    target.write_bytes(previous);prior[relative]=previous
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
for relative in hooks.UNITS:
    patched=(overlay/relative).read_text()
    assert hooks.unpatch(patched,relative).encode()==prior[relative], 'prior native/Cicero bytes lost'
    target=overlay/relative;target.write_bytes(target.read_bytes()+b'\n// subsequent owner EOF observer preserved\n')
    for tag,native,definition in hooks.UNITS[relative]:
        drift=prior[relative].decode().replace(definition,definition.replace('{','{\n int unknown_field;',1))
        try:hooks.patch(drift,relative)
        except SystemExit:pass
        else:raise AssertionError('native local type field drift admitted')
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshot={relative:((overlay/relative).read_bytes(),(overlay/relative).stat().st_mtime_ns) for relative in hooks.UNITS}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all(((overlay/r).read_bytes(),(overlay/r).stat().st_mtime_ns)==s for r,s in snapshot.items()), 'overlay not idempotent'
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
def flags_for(relative):
    target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/'+relative.removeprefix('Emu/')+'.o: '
    assert ninja.count(target)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
for relative in hooks.UNITS:
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('full actual boot-tag defining TU compile PASS:',relative,flush=True)

# Exact native local declaration bytes are kept in a test-only local scope.
# Full actual defining TUs above prove the real constructor/lambda scopes and
# the same ADL injection; this fixture never enters a native constructor/Pause.
definitions='\n'.join(definition+'\n static_assert(sizeof(b::'+tag+'::ExposeLocalType<'+native+'>)>0);'
                       for specs in hooks.UNITS.values() for tag,native,definition in specs)
unit=out/'native-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/PPUThread.h"\n'
    '#include "Utilities/Thread.h"\n#include "util/sysinfo.hpp"\n#include <unistd.h>\n#include "emucap_rpcs3_boot_tags.h"\n#include "emucap_rpcs3.h"\n'
    'namespace b=emucap_rpcs3::boot_tags;\n'
    'void expose_fixture_types(){auto refresh_l=[]{};\n'+definitions+'\n}\n'
    '#define EMUCAP_BOOT_TAGS_NATIVE_TEST\n#include "'+str(here/'boot_tags_test.cpp')+'"\n'
    'namespace logs {registerer::registerer(channel&) {}}\n'
    'namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}\n'
    'namespace fmt {[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}\n'
    'void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native mutex notification");}\n'
    'void native_boot_tags_checks(const b::FrozenBoundary& frozen,const b::VerifyDependency& verify){\n'
    'using Init=typename decltype(expose_type(b::init::Tag{}))::type;\n'
    'using Awake=typename decltype(expose_type(b::awake::Tag{}))::type;\n'
    'using Pause=typename decltype(expose_type(b::pause_message::Tag{}))::type;\n'
    'Init init;Awake awake;Pause worker;\n'
    'b::View view;view.native_load=b::NativeLoad::no_deserializer;b::State baseline,out;std::string error;\n'
    'auto read=[&]{return b::detail::read_init(&init,view,error)&&b::detail::read_awake(&awake,view,error)&&b::detail::read_pause(&worker,view,error);};\n'
    'check(read()&&b::project(view,frozen,verify,baseline,error),"native pristine local types admit");\n'
    'check(!init.pushed&&init.inited.load()==0&&!awake.pushed&&awake.awake_ppus.empty()&&!worker.m_thread,"native fields remain unchanged");\n'
    'init.inited=0x80000000u;check(read()&&view.init_inited==0x80000000u,"native atomic high bits read exactly");\n'
    'out=baseline;check(!b::project(view,frozen,verify,out,error)&&out==baseline,"native nonpristine init rejects atomically");init.inited=0;\n'
    'init.pushed=true;check(read()&&!b::project(view,frozen,verify,out,error)&&out==baseline,"native init pushed rejected");init.pushed=false;\n'
    'awake.pushed=true;check(read()&&!b::project(view,frozen,verify,out,error)&&out==baseline,"native awake pushed rejected");awake.pushed=false;\n'
    'awake.awake_ppus.emplace(17,nullptr);check(read()&&view.awake_count==1&&!b::project(view,frozen,verify,out,error)&&out==baseline,"native retained map rejected without dereferencing PPU pointers");awake.awake_ppus.clear();\n'
    'check(awake.dummy.try_lock(),"hold genuine native awake mutex");\n'
    'const auto saved_count=view.awake_count;check(!b::detail::read_awake(&awake,view,error)&&view.awake_count==saved_count,"busy native awake mutex fails atomically");awake.dummy.unlock();\n'
    'check(awake.dummy.try_lock_shared(),"hold actual native shared reader");\n'
    'check(read()&&b::project(view,frozen,verify,out,error)&&out==baseline,"genuine shared mutex permits pristine read");awake.dummy.unlock_shared();\n'
    'check(b::detail::read_init<Init>(nullptr,view,error)&&b::detail::read_awake<Awake>(nullptr,view,error)&&b::detail::read_pause<Pause>(nullptr,view,error),"exact native absence reads without FXO construction");\n'
    'check(!view.init_present&&!view.awake_present&&!view.pause_present,"native presence fields reset after prior present read");\n'
    '}\n')
flags=flags_for('Emu/Cell/PPUThread.cpp')
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_boot_tags.cpp'),str(source/'Utilities/mutex.cpp'),
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native-test')],cwd=build,check=True)
subprocess.run([str(out/'native-test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()), 'native/cache input changed'
print('native declaration/layout/overlay preservation, extracted native mutations/gen/mutex PASS; source/cache SHA256 unchanged')
PY
