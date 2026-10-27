#!/bin/bash
# Actual SDK config parser fixture; no source/cache edits, emulator or builder.
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ ! -f "$HERE/../experimental/private_input_config_v1.h" ]; then
  echo 'missing staged Native configuration API' >&2; exit 1
fi
python3 -B - "$HERE" "$1" <<'PY'
from pathlib import Path
import hashlib,json,shlex,subprocess,sys,tempfile
here=Path(sys.argv[1]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
evidence=Path(sys.argv[2]);evidence.mkdir(parents=True,exist_ok=False)
commands=json.loads((build/'compile_commands.json').read_text())
entry=next(e for e in commands if e['file'].endswith('/emucap/emucap_rpcs3.cpp'))
raw=shlex.split(entry['command']);compiler=raw.pop(0);flags=[];i=0
while i<len(raw):
    flag=raw[i]
    if flag in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
    if flag in ('-MD','-MMD') or flag.startswith('@'):i+=1;continue
    flags.append(flag);i+=1
units=['Utilities/Config.cpp','Utilities/StrFmt.cpp','rpcs3/util/yaml.cpp',
       'rpcs3/Emu/system_config_types.cpp','rpcs3/Emu/Io/pad_config_types.cpp']
watched=[build/'compile_commands.json',*(source/p for p in units),
    source/'Utilities/Config.h',source/'rpcs3/Emu/system_config.h',source/'rpcs3/Emu/Io/pad_config.h',
    source/'rpcs3/util/logs.cpp',source/'Utilities/Thread.h']
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
before={str(p):sha(p) for p in watched}
flags=['-I'+str(adapter/'experimental'),*flags,'-O1','-fno-lto','-ffunction-sections','-fdata-sections','-fexceptions']
with tempfile.TemporaryDirectory(prefix='rpcs3-private-config-sdk-') as td:
    out=Path(td);objects=[]
    for i,relative in enumerate(units):
        obj=out/(str(i)+'.o')
        subprocess.run([compiler,*flags,'-c',str(source/relative),'-o',str(obj)],cwd=entry['directory'],check=True)
        objects.append(obj)
    unit=out/'fixture.cpp'
    logs=(source/'rpcs3/util/logs.cpp').read_text()
    symbol=logs.index('void fmt_class_string<logs::level>::format')
    formatter=logs[logs.rfind('template',0,symbol):logs.index('\nnamespace logs',symbol)]
    unit.write_text('#include "stdafx.h"\n#include "util/logs.hpp"\n#include "Utilities/Thread.h"\n'
        'namespace logs {registerer::registerer(channel&) {}\n'
        'void message::broadcast(const char*, const fmt_type_info*, ...) const {} }\n'
        'namespace utils {u64 _get_main_tid(){return 1;}}\n'
        '[[noreturn]] void thread_ctrl::emergency_exit(std::string_view){std::abort();}\n'+formatter+'\n'
        '#include "'+str(here/'private_input_config_test.cpp')+'"\n')
    yaml=build/'3rdparty/yaml-cpp/yaml-cpp/libyaml-cpp.a';binary=out/'check'
    subprocess.run([compiler,*flags,str(unit),str(adapter/'experimental/private_input_config_v1.cpp'),*map(str,objects),str(yaml),'-Wl,--gc-sections',
        '-latomic','-lpthread','-o',str(binary)],cwd=entry['directory'],check=True)
    subprocess.run([str(binary)],check=True)
assert before=={str(p):sha(p) for p in watched},'SDK source/cache changed'
(evidence/'inputs.json').write_text(json.dumps(before,indent=2)+'\n')
(evidence/'selected-api.h').write_bytes((adapter/'experimental/private_input_config_v1.h').read_bytes())
(evidence/'selected-api.cpp').write_bytes((adapter/'experimental/private_input_config_v1.cpp').read_bytes())
print('Actual cfg_input/node_io + Config.cpp parser + yaml-cpp; diagnostic logging/thread bootstrap stubs only; SDK/cache unchanged',flush=True)
PY
