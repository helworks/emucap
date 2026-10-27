#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-diagnostic-identity.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
c++ -std=c++20 -O1 -pthread -I"$HERE/../host" \
  "$HERE/diagnostic_identity_test.cpp" "$HERE/../host/emucap_rpcs3_diagnostic_identity.cpp" -o "$OUT/test"
"$OUT/test"
if [ "${1:-}" = --unit-only ]; then exit 0; fi
test -f "$HERE/../experimental/apply-diagnostic-identity-hooks.py"
python3 - "$HERE" "$OUT" <<'PY'
from pathlib import Path
import hashlib,importlib,json,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.path.insert(0,str(adapter/'experimental'));sys.dont_write_bytecode=True
hooks=importlib.import_module('apply-diagnostic-identity-hooks')
paths=[source/'rpcs3'/s[0] for s in hooks.SPECS]
paths += [source/'rpcs3/util/fixed_typemap.hpp',source/'rpcs3/util/typeindices.hpp',source/'rpcs3/Emu/IdManager.h',build/'build.ninja',build/'CMakeCache.txt']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
overlay=out/'overlay'
subprocess.run(['python3',str(adapter/'experimental/apply-foreign-idm-hooks.py'),str(source),str(overlay)],check=True)
for relative,*_ in hooks.SPECS:
    target=overlay/relative;target.parent.mkdir(parents=True,exist_ok=True)
    target.write_bytes((source/'rpcs3'/relative).read_bytes()+b'\n// preserved existing EOF content\n')
subprocess.run(['python3',str(adapter/'experimental/apply-diagnostic-identity-hooks.py'),str(source),str(overlay)],check=True)
snapshots={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in overlay.rglob('*.cpp')}
subprocess.run(['python3',str(adapter/'experimental/apply-diagnostic-identity-hooks.py'),str(source),str(overlay)],check=True)
assert all((p.read_bytes(),p.stat().st_mtime_ns)==s for p,s in snapshots.items()),'overlay not idempotent'
for relative,tag,family,definition in hooks.SPECS:
    original=(source/'rpcs3'/relative).read_bytes()
    patched=(overlay/relative).read_bytes()
    assert b'// preserved existing EOF content' in patched
    newline=b'\r\n' if b'\r\n' in original else b'\n'
    assert patched.count(definition.replace('\n',newline.decode()).encode())==1,'native struct bytes changed'
    assert (b'\r\n' in original)==(b'\r\n' in patched),'native newline convention changed'
ninja=(build/'build.ninja').read_text()
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
subprocess.run([compiler,'--version'],check=True)
def flags_for(relative):
    target=f'build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/{relative.removeprefix("Emu/")}.o: '
    assert ninja.count(target)==1,target
    settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(target,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
    flags=['-I'+str(overlay),'-I'+str(adapter/'host'),'-I'+str((source/'rpcs3'/relative).parent)]
    for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
    return flags+['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
# Compile each ENTIRE actual defining TU: original local struct/function scope
# plus the actual injected exposure and EOF registrar; no native cache writes.
for relative,*_ in hooks.SPECS:
    subprocess.run([compiler,*flags_for(relative),'-fsyntax-only',str(overlay/relative)],cwd=build,check=True)
    print('actual full defining TU + exact local-type exposure compile PASS:',relative,flush=True)

# Link a bounded descriptor unit using native headers, the byte-exact local
# definitions, the same enclosing native function signatures/namespaces, and
# the actual emitted EOF registration code. Native function bodies abort if
# invoked; descriptor observation must never enter them or construct an FXO.
objects=[]
for relative,tag,family,definition in hooks.SPECS:
    if tag=='netctl':
        prefix='#include "Emu/Cell/ErrorCodes.h"\n#include "Emu/Cell/Modules/cellNetCtl.h"\nerror_code cellNetCtlGetInfo(s32 code, vm::ptr<CellNetCtlInfo> info) {\n (void)code;(void)info; if(false) {\n'
        suffix='\n static_assert(sizeof(logged_t)==256&&alignof(logged_t)==1);\n } if(emucap_test_forbid_native)std::abort();return {};\n}\n'
    else:
        prefix='#include "Emu/RSX/NV47/HW/nv4097.h"\nnamespace rsx {namespace nv4097 {void set_render_mode(context* ctx,u32 reg,u32 arg) {(void)ctx;(void)reg;switch(arg>>24) {default: {\n'
        suffix='\n static_assert(sizeof(logged_t)==256&&alignof(logged_t)==1);\n }} if(emucap_test_forbid_native)std::abort();\n}}}\n'
    expose=f'\n static_assert(sizeof(emucap_rpcs3::diagnostic_identity::{tag}::Expose<logged_t>)>0);\n'
    preamble='#include "stdafx.h"\n#include "Emu/IdManager.h"\nextern volatile bool emucap_test_forbid_native;\n'
    original_unit=preamble+prefix+definition+suffix
    baseline=out/(tag+'-baseline.cpp');baseline.write_text(original_unit)
    # Baseline compile verifies sizeof/align against the UNCHANGED native local
    # declaration without any friend exposure or diagnostic accessor header.
    baseline_flags=flags_for(relative)[1:]
    subprocess.run([compiler,*baseline_flags,'-fsyntax-only',str(baseline)],cwd=build,check=True)
    unit=out/(tag+'-native.cpp')
    unit.write_text(preamble+'#include "emucap_rpcs3_diagnostic_identity.h"\n'+prefix+definition+expose+suffix+hooks.registration(tag,family)+f'''
std::array<emucap_rpcs3::diagnostic_identity::Binding,2> emucap_test_{tag}_bindings() {{
  using Native=emucap_diagnostic_{tag}_native;
  using Binding=emucap_rpcs3::diagnostic_identity::Binding;
  const auto* a=g_fxo->emucap_idm_descriptor<Native>(false);
  const auto* b=g_fxo->emucap_idm_descriptor<Native>(true);
  const auto name=g_fxo->get_name<Native>();
  return {{Binding{{"{family}",name,a,a->destroy,sizeof(Native),alignof(Native)}},
           Binding{{"{family}",name,b,b->destroy,sizeof(Native),alignof(Native)}}}};
}}
''')
    obj=out/(tag+'.o');objects.append(str(obj))
    subprocess.run([compiler,*flags_for(relative),'-c',str(unit),'-o',str(obj)],cwd=build,check=True)
flags=flags_for(hooks.SPECS[0][0])
subprocess.run([compiler,*flags,'-DEMUCAP_DIAGNOSTIC_NATIVE_TEST',str(here/'diagnostic_identity_test.cpp'),
                str(adapter/'host/emucap_rpcs3_diagnostic_identity.cpp'),*objects,
                '-Wl,--gc-sections','-latomic','-lpthread','-o',str(out/'native-test')],cwd=build,check=True)
subprocess.run([str(out/'native-test')],check=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==sha for p,sha in before.items()),'native/cache inputs changed'
print('native descriptor identities and local layouts proven; source/header/cache SHA256 unchanged; /tmp overlay only')
PY
