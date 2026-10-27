#!/bin/bash
# Isolated SDK test: real native FXO iterator and admission policy, /tmp outputs.
set -euo pipefail
ulimit -c 0
test -f /.dockerenv || { echo 'use harness/continuation/linux-run.sh rpcs3' >&2; exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-admission-observer.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" "$@" <<'PY'
from pathlib import Path
import hashlib,json,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:3]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
if sys.argv[3:]:raise SystemExit('no arguments')
pin=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
assert pin=='2d103407f8715a4feff64012bd2d195878965822','SDK pin mismatch'
specs=[('Emu/Cell/Modules/cellNetCtl.cpp','net_type','\t\tstruct logged_t\n\t\t{\n\t\t\tstd::array<atomic_t<bool>, 256> logged_code{};\n\t\t};'),
       ('Emu/RSX/NV47/HW/nv4097.cpp','nv_type','\t\t\t\tstruct logged_t\n\t\t\t\t{\n\t\t\t\t\tatomic_t<u8> logged_cause[256]{};\n\t\t\t\t};'),
       ('Emu/Cell/PPUThread.cpp',None,'struct disable_precomp_t\n{\n\tatomic_t<bool> disable = false;\n};'),
       ('Emu/Cell/lv2/sys_net.cpp','host_log_type','\t\tstruct log_t\n\t\t{\n\t\t\tatomic_t<bool> logged = false;\n\t\t};')]
paths=[source/'rpcs3'/s[0] for s in specs]+[source/'rpcs3/Emu/IdManager.h',source/'rpcs3/util/fixed_typemap.hpp',source/'rpcs3/util/typeindices.hpp',build/'compile_commands.json',adapter/'host/emucap_rpcs3_fxo_admission.h',adapter/'host/emucap_rpcs3_diagnostic_identity.h',adapter/'host/emucap_rpcs3_diagnostic_identity.cpp']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
unit='#include "stdafx.h"\n#include "Emu/IdManager.h"\n#include <type_traits>\n'
for relative,factory,definition in specs:
    text=(source/'rpcs3'/relative).read_text();assert text.count(definition)==1,'source declaration drift: '+relative
    print('source-extracted declaration',relative,hashlib.sha256(definition.encode()).hexdigest(),flush=True)
    name='log_t' if factory=='host_log_type' else 'logged_t'
    unit+=(f'auto {factory}() {{\n'+definition+f'\nreturn std::type_identity<{name}>{{}};\n}}\n') if factory else definition+'\n'
unit+='#include "'+str(here/'admission_observer_test.cpp')+'"\n'
fixture=out/'fixture.cpp';fixture.write_text(unit)
entries=json.loads((build/'compile_commands.json').read_text())
def sdk_flags(entry):
    command=shlex.split(entry['command']);compiler=command.pop(0);flags=[];i=0
    while i<len(command):
        arg=command[i]
        if arg in ('-o','-c'):i+=2;continue
        if arg.startswith('@'):i+=1;continue
        flags.append(arg);i+=1
    return compiler,flags
entry=next(e for e in entries if e['file'].endswith('/emucap/emucap_rpcs3.cpp'))
compiler,flags=sdk_flags(entry)
# Keep actual SDK definitions/includes/C++ dialect and bridge exception support.
assert next(x for x in reversed(flags) if x in ('-fexceptions','-fno-exceptions'))=='-fexceptions'
flags=['-I'+str(adapter/'host'),'-I'+str(adapter/'experimental'),*flags,'-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
subprocess.run([compiler,'--version'],check=True)
print('actual SDK headers; real g_fxo; real 197-family policy; no recipe/cache/native job',flush=True)
native=next(e for e in entries if e['file'].endswith('/Cell/PPUThread.cpp'))
native_compiler,native_flags=sdk_flags(native)
assert next(x for x in reversed(native_flags) if x in ('-fexceptions','-fno-exceptions'))=='-fno-exceptions'
subprocess.run([native_compiler,'-I'+str(adapter/'host'),'-I'+str(adapter/'experimental'),*native_flags,'-O1','-fno-lto','-fsyntax-only',str(adapter/'experimental/admission_observer.cpp')],cwd=native['directory'],check=True)
print('observer actual Native SDK -fno-exceptions syntax PASS; throwing fixture uses separate bridge -fexceptions flags',flush=True)
subprocess.run([compiler,*flags,str(fixture),str(adapter/'experimental/admission_observer.cpp'),str(adapter/'host/emucap_rpcs3_diagnostic_identity.cpp'),'-Wl,--gc-sections','-latomic','-pthread','-o',str(out/'test')],cwd=entry['directory'],check=True)
run=subprocess.run([str(out/'test')])
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==h for p,h in before.items()),'native/header/cache/policy changed'
print('read-only SDK/policy/identity SHA256',len(before),'inputs unchanged',flush=True)
raise SystemExit(run.returncode)
PY
