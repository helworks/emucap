#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-audio-idle.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
overlay=out/'overlay'
subprocess.run(['python3',str(adapter/'experimental/apply-audio-device-hooks.py'),str(source),str(overlay)],check=True)
ninja=(build/'build.ninja').read_text();target='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/Cell/Modules/cellAudio.cpp.o: '
assert ninja.count(target)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str(adapter/'experimental')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,*flags,'-c',str(adapter/'host/emucap_rpcs3_audio.cpp'),'-o',str(out/'native.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,'-iquote',str(source/'rpcs3/Emu/Cell/Modules'),'-fsyntax-only',str(overlay/'Emu/Cell/Modules/cellAudio.cpp')],cwd=build,check=True)
subprocess.run([compiler,*flags,'-DEMUCAP_AUDIO_COMPONENT_TEST=1','-c',str(adapter/'host/emucap_rpcs3_audio.cpp'),'-o',str(out/'component.o')],cwd=build,check=True)
subprocess.run([compiler,*flags,str(here/'audio_test.cpp'),str(out/'component.o'),'-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'audio-test')],cwd=build,check=True)
subprocess.run([str(out/'audio-test')],check=True)
print('native cellAudio fields compiled; actual port/mute/actor tests PASS')
PY
