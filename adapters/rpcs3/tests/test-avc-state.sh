#!/bin/bash
set -euo pipefail
ulimit -c 0
test -f /.dockerenv || { echo 'run through harness/continuation/linux-run.sh avc-state' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-avc-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -I"$HERE/../host" "$HERE/avc_state_test.cpp" "$HERE/../host/emucap_rpcs3_avc_state.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ];then exit 0;fi
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.dont_write_bytecode=True;sys.path.insert(0,str(adapter/'experimental'))
hooks=importlib.import_module('apply-avc-state-hooks');sysutil=importlib.import_module('apply-sysutil-hooks')
paths=[source/'rpcs3'/relative for relative,_,_ in hooks.SPECS]
paths += [source/'rpcs3/Emu/Cell/Modules/cellSysutil.cpp',source/'rpcs3/Emu/Cell/Modules/cellSysutil.h',
          source/'rpcs3/Emu/Cell/Modules/cellSysutilAvc.h',source/'rpcs3/Emu/Cell/Modules/cellSysutilAvc2.h',
          source/'rpcs3/Emu/Cell/Modules/cellCrossController.h',source/'rpcs3/util/fixed_typemap.hpp',
          source/'Utilities/mutex.h',source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay';prior={}
for relative,_,_ in hooks.SPECS:
    target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
    previous=(source/'rpcs3'/relative).read_bytes()+b'\n// preserved previous owner EOF observer\n'
    target.write_bytes(previous);prior[relative]=previous
recipe=adapter/'experimental/apply-avc-state-hooks.py'
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
for i,(relative,name,sha) in enumerate(hooks.SPECS):
    target=overlay/relative
    assert hooks.unpatch(target.read_text(),i).encode()==prior[relative]
    native=hooks.definition(prior[relative].decode(),name,sha)
    for field in ('int unknown_field;', 'bool unknown_field;'):
        drift=prior[relative].decode().replace(native,native.replace('{','{\n '+field,1),1)
        try:hooks.patch(drift,i)
        except SystemExit:pass
        else:raise AssertionError('native AVC field mutation admitted')
    target.write_bytes(target.read_bytes()+b'\n// preserved subsequent owner EOF observer\n')
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
targets=[overlay/relative for relative,_,_ in hooks.SPECS]+[overlay/'Emu/Cell/Modules/cellSysutil.cpp']
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in targets}
subprocess.run(['python3',str(recipe),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==snapshot for p,snapshot in snapshots.items()),'overlay not idempotent'
sysutil_overlay=(overlay/'Emu/Cell/Modules/cellSysutil.cpp').read_text()
assert sysutil.BODY in sysutil_overlay
assert 'error_code cellSysutilCheckCallback(ppu_thread& ppu)\n{\n\temucap_rpcs3::sysutil::DispatchCall emucap_sysutil_dispatch_call;' in sysutil_overlay
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
def flags_for(relative):
    anchor='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/'+relative.removeprefix('Emu/')+'.o: '
    assert ninja.count(anchor)==1
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(anchor,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
for relative,_,_ in hooks.SPECS:
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('full actual AVC defining TU syntax PASS:',relative,flush=True)
definitions='\n'.join(hooks.definition((source/'rpcs3'/relative).read_text(),name,sha) for relative,name,sha in hooks.SPECS)
sysutil_source=(source/'rpcs3/Emu/Cell/Modules/cellSysutil.cpp').read_text()
unit=out/'avc-native.cpp'
unit.write_text('#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include "Emu/Cell/PPUModule.h"\n#include "Emu/System.h"\n'
    '#include "Emu/Cell/Modules/cellSysutil.h"\n#include "Emu/Cell/Modules/cellSysutilAvc.h"\n#include "Emu/Cell/Modules/cellSysutilAvc2.h"\n'
    '#include "Emu/Cell/Modules/cellCrossController.h"\n#include "Emu/Cell/Modules/cellMsgDialog.h"\n#include "Emu/localized_string.h"\n'
    '#include "Emu/Cell/Modules/sceNp2.h"\n#include "Utilities/lockless.h"\n#include "util/sysinfo.hpp"\n#include <deque>\n#include <set>\n'
    '#include "emucap_rpcs3_avc_state.h"\n#include "emucap_rpcs3_sysutil.h"\n'
    'atomic_t<usz> g_sysutil_callback_id_assigner=0;\nstruct avc_cb_handle_t{};struct avc2_cb_handle_t{};\n'
    'void finish_callback(ppu_thread&,s32,vm::ptr<void>);\n'+definitions+'\n'
    +hooks.definition(sysutil_source,'sysutil_cb_manager')+'\n'+''.join(hooks.BODIES)+sysutil.BODY
    +'\n#define EMUCAP_AVC_NATIVE_TEST\n#include "'+str(here/'avc_state_test.cpp')+'"\n')
flags=flags_for(hooks.SPECS[0][0])
subprocess.run([compiler,*flags,str(unit),str(adapter/'host/emucap_rpcs3_avc_state.cpp'),
                str(adapter/'host/emucap_rpcs3_sysutil.cpp'),str(source/'Utilities/mutex.cpp'),
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native-test')],cwd=build,check=True)
subprocess.run([str(out/'native-test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/header/cache input changed'
print('actual typed getters/mutex/Sysutil popped-local-frame guards PASS; prior/subsequent overlays preserved; native/cache SHA256 unchanged:',len(before))
PY
