#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'use linux-run.sh rpcs3-video-config' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-video-config.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
if not (adapter/'host/emucap_rpcs3_video_config.h').exists():raise SystemExit('RED: two native video config FXOs have no typed pure witness')
sys.dont_write_bytecode=True;sys.path.insert(0,str(adapter/'experimental'))
hooks=importlib.import_module('apply-video-config-hooks')
paths=[source/'rpcs3/Emu/RSX/Utils/rsx_utils.h',source/'rpcs3/Emu/RSX/Utils/rsx_utils.cpp',
       source/'rpcs3/Emu/Cell/Modules/cellResc.h',source/'rpcs3/Emu/Cell/Modules/cellResc.cpp',
       build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
# Preserve another owner's existing EOF content without changing native files.
for relative in hooks.UNITS:
    target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
    target.write_bytes((source/'rpcs3'/relative).read_bytes()+b'\n// video-config-test existing owner EOF\n')
prior={r:(overlay/r).read_bytes() for r in hooks.UNITS}
hooks.apply(source,overlay);once={r:(overlay/r).read_bytes() for r in hooks.UNITS};hooks.apply(source,overlay)
assert all((overlay/r).read_bytes()==once[r] and hooks.unpatch((overlay/r).read_bytes(),r)==prior[r] for r in hooks.UNITS)
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
def flags_for(relative):
    target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/'+relative+'.o: '
    assert ninja.count(target)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M))
    flags=['-I'+str(overlay),'-I'+str(adapter/'host')]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
for relative in hooks.UNITS:
    flags=flags_for(str(Path(relative).relative_to('Emu')))
    subprocess.run([compiler,*flags,'-I'+str((source/'rpcs3'/relative).parent),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('actual full native TU + preserved EOF + video reader syntax PASS:',relative,flush=True)
flags=flags_for('RSX/Utils/rsx_utils.cpp')
native=(source/'rpcs3/Emu/RSX/Utils/rsx_utils.cpp').read_text()
start=native.index('\tavconf::avconf() noexcept');end=native.index('\n\tu32 avconf::get_compatible_gcm_format()',start)
ctor=native[start:end]
unit=out/'video-native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/RSX/Utils/rsx_utils.h"\n'
 '#include "Emu/Cell/Modules/cellResc.h"\n#include "Emu/Cell/Modules/cellVideoOut.h"\n'
 '#include "Emu/system_config_types.h"\n#include "emucap_rpcs3_video_config.h"\n'
 # Keep the exact native avconf ctor body; isolate only its host-config INPUT
 # using the native video_aspect enum. This fixture is not a cfg_root object.
 'namespace rsx { namespace { struct VideoConfigInput {struct {video_aspect aspect_ratio=video_aspect::_16_9;} video;}; const VideoConfigInput g_cfg{}; }\n'+ctor+'\n}\n'+hooks.registrar('Emu/RSX/Utils/rsx_utils.cpp').decode()+
 hooks.registrar('Emu/Cell/Modules/cellResc.cpp').decode()+
 '#include "'+str(here/'video_config_test.cpp')+'"\n')
subprocess.run([compiler,*flags,'-c',str(adapter/'host/emucap_rpcs3_video_config.cpp'),'-o',str(out/'helper.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(unit),str(out/'helper.o'),'-Wl,--gc-sections',
               '-latomic','-pthread','-o',str(out/'test')],cwd=build,check=True)
subprocess.run([str(out/'test')],check=True)
# Meaningful sensitivity RED: omit the actual FINAL retained RESC field only in
# a temporary helper, and require the same native semantic test to reject it.
text=(adapter/'host/emucap_rpcs3_video_config.cpp').read_text()
last='        words.emplace_back("video.resc.config.flip_mode",v->config.flip_mode);'
assert text.count(last)==1
fault=out/'missing-last-field.cpp';fault.write_text(text.replace(last,'',1))
subprocess.run([compiler,*flags,'-c',str(fault),'-o',str(out/'fault.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(unit),str(out/'fault.o'),'-Wl,--gc-sections','-latomic','-pthread','-o',str(out/'fault-test')],cwd=build,check=True)
failure=subprocess.run([str(out/'fault-test')],stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True)
assert failure.returncode!=0 and 'missing video.resc.config.flip_mode' in failure.stdout,failure.stdout
print('sensitivity RED PASS: missing actual final config.flip_mode rejected:',failure.stdout.strip())
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items())
print('read-only SHA256',len(before),'native/cache inputs unchanged; preservation/idempotence PASS')
print('actual avconf constructor SHA256',hashlib.sha256(ctor.encode()).hexdigest())
PY
