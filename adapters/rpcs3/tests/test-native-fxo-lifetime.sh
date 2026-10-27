#!/bin/bash
# Actual pinned SDK syntax only; never run Ninja or modify the Native cache.
set -euo pipefail
test -f /.dockerenv
ROOT=/home/helena/dev/helworks-emu
python3 - "$ROOT" <<'PY'
from pathlib import Path
import hashlib,json,shlex,shutil,subprocess,sys,tempfile
root=Path(sys.argv[1]);adapter=root/'emucap/adapters/rpcs3';source=adapter/'work/rpcs3';build=source/'build-emucap'
watched=[build/'compile_commands.json',source/'rpcs3/util/fixed_typemap.hpp',source/'rpcs3/Emu/System.cpp']
before={p:hashlib.sha256(p.read_bytes()).hexdigest() for p in watched}
commands=json.loads(watched[0].read_text())
entry=next(e for e in commands if e['file'].endswith('/emucap/emucap_rpcs3.cpp'))
args=shlex.split(entry['command']);compiler=args.pop(0);flags=[];i=0
while i<len(args):
    value=args[i]
    if value in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
    if value in ('-MD','-MMD') or value.startswith('@'):i+=1;continue
    flags.append(value);i+=1
with tempfile.TemporaryDirectory(prefix='rpcs3-fxo-sdk-') as td:
    overlay=Path(td)
    for subtree in ('Utilities','rpcs3'):
        for original in (source/subtree).rglob('*'):
            if not original.is_file() or original.suffix not in ('.h','.hpp','.inl'):continue
            target=overlay/original.relative_to(source);target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(original,target)
    target=overlay/'rpcs3/Emu/System.cpp';target.parent.mkdir(parents=True,exist_ok=True)
    target.write_bytes(subprocess.check_output(['git','-C',str(source),'show','2d103407f8715a4feff64012bd2d195878965822:rpcs3/Emu/System.cpp']))
    subprocess.run(['python3',str(adapter/'experimental/apply-fxo-lifetime-hooks.py'),str(source),str(overlay)],check=True)
    includes=['-I'+str(overlay),'-I'+str(overlay/'rpcs3'),'-I'+str(adapter/'experimental'),'-I'+str(adapter/'host'),'-I'+str(root/'emucap/adapters/_common')]
    for enabled in (False,True):
        mode=['-DEMUCAP_RPCS3_FXO_LIFETIME_HOOKS=1'] if enabled else []
        subprocess.run([compiler,*includes,*flags,*mode,'-fexceptions','-O0','-fno-lto','-fsyntax-only',str(adapter/'experimental/native_fxo_lifetime.cpp')],cwd=entry['directory'],check=True)
        print('Native FXO facade actual SDK syntax PASS; hook macro',enabled,flush=True)
    unit=overlay/'native-header-probe.cpp'
    unit.write_text('''#include "stdafx.h"
#include "Emu/IdManager.h"
#include "native_fxo_lifetime.h"
struct FxoSyntaxValue {
  int value=1;
  FxoSyntaxValue()=default;
  FxoSyntaxValue(const FxoSyntaxValue&)=delete;
  FxoSyntaxValue& operator=(const FxoSyntaxValue&)=delete;
};
template<class T> struct FxoSyntaxTemplate {
  explicit FxoSyntaxTemplate(T) {}
  FxoSyntaxTemplate(const FxoSyntaxTemplate&)=delete;
  FxoSyntaxTemplate& operator=(const FxoSyntaxTemplate&)=delete;
};
bool native_created_entry_probe() { return g_fxo->emucap_created_nonempty(); }
void native_versioned_wrapper_probe(utils::serial& serial) {
  auto access=emucap_rpcs3::native_fxo_lifetime::access_v1(g_fxo);
  access.reset();
  access.init<FxoSyntaxValue>();
  access.need<FxoSyntaxValue>();
  access.init<FxoSyntaxTemplate>(1);
  access.init(false);
  access.save(serial);
  access.clear();
}
''')
    subprocess.run([compiler,*includes,*flags,'-fno-exceptions','-O0','-fno-lto','-fsyntax-only',str(unit)],cwd=entry['directory'],check=True)
    print('Native typemap accessor and versioned typed/bulk/CTAD/need/save wrappers SDK -fno-exceptions syntax PASS; no storage read/run',flush=True)
    system=next(e for e in commands if e['file'].endswith('/Emu/System.cpp'))
    raw=shlex.split(system['command']);system_compiler=raw.pop(0);system_flags=[];i=0
    while i<len(raw):
        value=raw[i]
        if value in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
        if value in ('-MD','-MMD') or value.startswith('@'):i+=1;continue
        system_flags.append(value);i+=1
    subprocess.run([system_compiler,*includes,*system_flags,'-O0','-fno-lto','-fsyntax-only',str(target)],cwd=system['directory'],check=True)
    print('Actual complete System.cpp versioned callsite SDK syntax PASS; header emitter coverage/global eligibility still false',flush=True)
assert all(hashlib.sha256(p.read_bytes()).hexdigest()==digest for p,digest in before.items())
print('SDK/cache inputs unchanged; syntax only, no lease/coverage/runtime claim',flush=True)
PY
