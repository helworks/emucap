#!/usr/bin/env python3
"""Actual Native/Qt regression only; original SDK and caches stay read-only."""
from pathlib import Path
import hashlib,importlib.util,json,os,shlex,shutil,subprocess,sys,tempfile
sys.dont_write_bytecode=True
if not Path('/.dockerenv').is_file():raise SystemExit('Docker SDK fixture only')
here=Path(__file__).resolve().parent;adapter=here.parent;exp=adapter/'experimental';source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.path.insert(0,str(exp))
spec=importlib.util.spec_from_file_location('gyro_recipe',exp/'apply-native-input-hooks.py')
recipe=importlib.util.module_from_spec(spec);spec.loader.exec_module(recipe)
commands=json.loads((build/'compile_commands.json').read_text())
entry=next(e for e in commands if e['file'].endswith('/Input/mouse_gyro_handler.cpp'))
raw=shlex.split(entry['command']);compiler=raw.pop(0);flags=[];i=0
while i<len(raw):
    flag=raw[i]
    if flag in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
    if flag in ('-MD','-MMD') or flag.startswith('@'):i+=1;continue
    flags.append(flag);i+=1
watched=[source/p for p in recipe.TARGETS]+[build/'compile_commands.json']
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
before={str(p):sha(p) for p in watched}
evidence=Path(sys.argv[1]);evidence.mkdir(parents=True,exist_ok=False)
with tempfile.TemporaryDirectory(prefix='rpcs3-private-gyro-') as td:
    overlay=Path(td)
    for root in ('Utilities','rpcs3'):
        for original in (source/root).rglob('*'):
            if not original.is_file() or original.suffix not in ('.h','.hpp','.inl'):continue
            target=overlay/original.relative_to(source);target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(original,target)
    recipe.apply(source,overlay)
    flags=['-I'+str(overlay),'-I'+str(overlay/'rpcs3'),'-I'+str(exp),'-I'+str(adapter/'host'),*flags,
        '-DEMUCAP_RPCS3_PRIVATE_INPUT=1','-O1','-fno-lto','-fexceptions','-ffunction-sections','-fdata-sections']
    logs=(source/'rpcs3/util/logs.cpp').read_text();symbol=logs.index('void fmt_class_string<logs::level>::format')
    formatter=logs[logs.rfind('template',0,symbol):logs.index('\nnamespace logs',symbol)]
    fixture=overlay/'fixture.cpp'
    fixture.write_text('#include "stdafx.h"\n#include "util/logs.hpp"\n#include "Utilities/Thread.h"\n'
        'namespace logs {registerer::registerer(channel&) {}\nvoid message::broadcast(const char*, const fmt_type_info*, ...) const {} }\n'
        'namespace utils {u64 _get_main_tid(){return 1;}}\n'
        '[[noreturn]] void thread_ctrl::emergency_exit(std::string_view){std::abort();}\n'+formatter+'\n'
        '#include "'+str(here/'private_gyro_native_test.cpp')+'"\n')
    binary=overlay/'check';qt=shlex.split(subprocess.check_output(['pkg-config','--libs','Qt6Gui','Qt6Core'],text=True))
    subprocess.run([compiler,*flags,str(fixture),str(overlay/'rpcs3/Input/mouse_gyro_handler.cpp'),
        str(exp/'native_input_profile.cpp'),'-Wl,--gc-sections',*qt,'-latomic','-lpthread','-o',str(binary)],cwd=entry['directory'],check=True)
    subprocess.run([str(binary)],env=dict(os.environ,QT_QPA_PLATFORM='offscreen'),check=True)
    shutil.copyfile(overlay/'rpcs3/Input/mouse_gyro_handler.cpp',evidence/'mouse_gyro_handler.cpp')
assert before=={str(p):sha(p) for p in watched},'original SDK/cache inputs changed'
(evidence/'inputs.json').write_text(json.dumps(before,indent=2)+'\n')
print('Native production Reader/guard and complete actual gyro TU linked/run; no emulator or full-state claim')
