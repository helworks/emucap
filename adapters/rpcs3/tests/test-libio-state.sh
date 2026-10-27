#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-libio-state' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-libio-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
original=source/'rpcs3/Emu/Cell/Modules/sys_io_.cpp'
paths=[original,source/'rpcs3/Emu/Cell/lv2/sys_event.cpp',source/'rpcs3/Emu/Cell/lv2/sys_event.h',
       source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
recipe=adapter/'experimental/apply-libio-state-hooks.py'
sys.dont_write_bytecode=True
spec=importlib.util.spec_from_file_location('libio_recipe',recipe);module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
overlay=out/'overlay';patched=overlay/module.RELATIVE
patched.parent.mkdir(parents=True)
prior=original.read_bytes()+b'\n// preserved existing EOF observer\n'
patched.write_bytes(prior)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert patched.read_bytes().startswith(prior),'prior defining-TU content lost'
manifest=overlay/'libio-state-manifest.json'
snapshot={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in [patched,manifest]}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshot.items()),'non-idempotent overlay'
# Exact type drift, including new opaque callbacks, must fail before admission.
for changed in [prior.decode().replace('u32 queue_id = 0;','u32 queue_id = 0;\n\tvoid (*opaque_callback)() = nullptr;'),
                prior.decode()+module.NATIVE_DEFINITION,
                patched.read_text()+'\n// EMUCAP_LIBIO_STATE_conflicting\n']:
    try: module.patch(changed)
    except SystemExit: pass
    else: raise AssertionError('unsupported native shape/conflicting overlay admitted')
print('exact native shape guard rejects opaque callback/type drift and conflicts; prior TU bytes preserved',flush=True)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/sys_io_.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host'),'-I'+str(original.parent)]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
text=original.read_text();start=text.index('struct libio_sys_config\n{');end=text.index('\n};',start)+3
native=text[start:end];assert text.count(native)==1
events=(source/'rpcs3/Emu/Cell/lv2/sys_event.cpp').read_text();ctor_start=events.index('lv2_event_queue::lv2_event_queue(u32 protocol,')
constructor=events[ctor_start:events.index('\nlv2_event_queue::lv2_event_queue(utils::serial&',ctor_start)]
observer=patched.read_text()[len(prior.decode()):]
unit=out/'native-test.cpp'
unit.write_text(text[:text.index('LOG_CHANNEL(sys_io);')]+native+'\nnamespace id_manager { thread_local u32 g_id=0; }\n'+
                constructor+observer+'\n#include "'+str(here/'libio_state_test.cpp')+'"\n')
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_libio_state.cpp'),str(source/'Utilities/mutex.cpp'),
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
subprocess.run([compiler,'-I'+str(overlay),*flags,'-fsyntax-only',str(patched)],cwd=build,check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/cache input changed'
print('full actual sys_io_ TU compiles; exact native aggregate + actual shared_mutex; cached compiler flags')
print('native/cache SHA256 unchanged; /tmp-only products; no wall timeout, native service, Ninja or cache write; PASS')
PY
