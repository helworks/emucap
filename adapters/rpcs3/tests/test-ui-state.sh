#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-ui-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -I"$HERE/../host" -I"$HERE/../../_common" \
  "$HERE/ui_state_test.cpp" "$HERE/../host/emucap_rpcs3_ui_state.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ];then exit 0;fi
test -f "$HERE/../experimental/apply-ui-state-hooks.py"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.path.insert(0,str(adapter/'experimental'));sys.dont_write_bytecode=True
hooks=importlib.import_module('apply-ui-state-hooks');sysutil=importlib.import_module('apply-sysutil-hooks')
paths=[source/'rpcs3'/relative for relative,_ in hooks.UNITS]
paths += [source/'rpcs3/Emu/Cell/Modules/cellSysutil.h',source/'rpcs3/util/fixed_typemap.hpp',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay';recipe=adapter/'experimental/apply-ui-state-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in overlay.rglob('*.cpp')}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshots.items()),'UI/sysutil overlay not idempotent'
assert sysutil.BODY.encode() in (overlay/'Emu/Cell/Modules/cellSysutil.cpp').read_bytes()
assert b'{\n\temucap_rpcs3::sysutil::DispatchCall emucap_sysutil_dispatch_call;' in (overlay/'Emu/Cell/Modules/cellSysutil.cpp').read_bytes()
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
def flags_for(relative):
    target=f'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/{relative.removeprefix("Emu/")}.o: '
    assert ninja.count(target)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
for relative,_ in hooks.UNITS:
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('full actual UI defining TU compile PASS:',relative,flush=True)
def definition(text,name):
    start=text.index('struct '+name+'\n{');end=text.index('{',start)+1;depth=1
    while depth:
        depth+=(text[end]=='{')-(text[end]=='}');end+=1
    assert text[end]==';'
    return text[start:end+1]+'\n'
native_sources=[(source/'rpcs3'/relative).read_text() for relative,_ in hooks.UNITS]
definitions=''.join(definition(text,name) for text,name in zip(native_sources,['user_info_manager','browser_info','sysutil_cb_manager']))
unit=out/'ui-native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/PPUModule.h"\n#include "Emu/Cell/Modules/cellSysutil.h"\n#include "Emu/Cell/Modules/cellWebBrowser.h"\n#include "Utilities/lockless.h"\n#include <deque>\n#include "emucap_rpcs3_ui_state.h"\n#include "emucap_rpcs3_sysutil.h"\n'
    +'atomic_t<usz> g_sysutil_callback_id_assigner=0;\n'+definitions+hooks.USER+hooks.BROWSER+sysutil.BODY+hooks.MENU
    +'\n#define EMUCAP_UI_NATIVE_TEST\n#include "'+str(here/'ui_state_test.cpp')+'"\n')
flags=flags_for(hooks.UNITS[0][0])
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_ui_state.cpp'),
                str(adapter/'host/emucap_rpcs3_sysutil.cpp'),str(source/'Utilities/mutex.cpp'),
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native-test')],cwd=build,check=True)
subprocess.run([str(out/'native-test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/header/cache inputs changed'
print('exact native const types, real mutex, actual sysutil opaque queue/frame guards PASS; source/header/cache SHA256 unchanged')
PY
