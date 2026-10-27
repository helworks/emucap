#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh rpcs3-avconf' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-avconf.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib.util,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
original=source/'rpcs3/Emu/Cell/Modules/cellAvconfExt.cpp';audio=original.parent/'cellAudioIn.h'
paths=[original,audio,source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
recipe=adapter/'experimental/apply-avconf-hooks.py'
sys.dont_write_bytecode=True
spec=importlib.util.spec_from_file_location('avconf_recipe',recipe);module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
overlay=out/'overlay';patched=overlay/module.RELATIVE
patched.parent.mkdir(parents=True)
prior=original.read_bytes()+b'\n// preserve existing EOF observers\n';patched.write_bytes(prior)
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert patched.read_bytes().startswith(prior),'prior native TU/overlay content lost'
observer=patched.read_text()[len(prior.decode()):]
patched.write_bytes(patched.read_bytes()+b'\n// preserve subsequent EOF observers too\n')
manifest=overlay/'avconf-manifest.json'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshot={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in [patched,manifest]}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshot.items()),'non-idempotent avconf overlay'
for changed in [prior.decode().replace('std::vector<device_info> devices;','std::vector<device_info> devices;\n\tvoid (*opaque_callback)() = nullptr;'),
                prior.decode()+module.NATIVE_DEFINITION,patched.read_text()+'\n// EMUCAP_AVCONF_conflict\n']:
    try: module.patch(changed)
    except SystemExit: pass
    else: raise AssertionError('unsupported native shape/conflicting observer admitted')
try: module.check_audio_types(audio.read_text().replace('u8 reserved[12];','u8 reserved[13];'))
except SystemExit: pass
else: raise AssertionError('AudioIn native type drift admitted')
print('exact manager/AudioIn shape guards PASS; original and chained EOF content preserved; overlay idempotent',flush=True)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/cellAvconfExt.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host'),'-I'+str(original.parent)]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
text=original.read_text();start=text.index('struct avconf_manager\n{');end=text.index('\n};',start)+3
native=text[start:end];assert text.count(native)==1
unit=out/'native-test.cpp'
unit.write_text('#include "stdafx.h"\n#include "Utilities/mutex.h"\n#include "Emu/Memory/vm_ptr.h"\n'
                '#include "Emu/Cell/Modules/cellAudioIn.h"\n#include <optional>\n'+native+observer+
                '\n#include "'+str(here/'avconf_test.cpp')+'"\n')
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_avconf.cpp'),str(source/'Utilities/mutex.cpp'),
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
subprocess.run([compiler,'-I'+str(overlay),*flags,'-fsyntax-only',str(patched)],cwd=build,check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/cache input changed'
print('full actual cellAvconfExt TU compiles; native manager/AudioIn types + actual shared_mutex; cached compiler flags')
print('native pin',module.PIN)
print('native/cache SHA256 unchanged; /tmp-only products; no wall timeout, device poll, native service, Ninja or cache write; PASS')
PY
