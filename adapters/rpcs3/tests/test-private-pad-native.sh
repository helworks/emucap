#!/bin/bash
# Focused real Native Pad + exact pad_get_data body, never an emulator run.
set -euo pipefail
test -f /.dockerenv
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 -B - "$HERE" "$1" <<'PY'
from pathlib import Path
import hashlib,importlib.util,json,shlex,shutil,subprocess,sys,tempfile
here=Path(sys.argv[1]);adapter=here.parent;source=adapter/'work/rpcs3';exp=adapter/'experimental'
build=source/'build-emucap';evidence=Path(sys.argv[2]);evidence.mkdir(parents=True,exist_ok=False)
sys.dont_write_bytecode=True;sys.path.insert(0,str(exp))
spec=importlib.util.spec_from_file_location('input_recipe',exp/'apply-native-input-hooks.py')
recipe=importlib.util.module_from_spec(spec);spec.loader.exec_module(recipe)
commands=json.loads((build/'compile_commands.json').read_text())
watched=[build/'compile_commands.json',source/'rpcs3/Emu/Io/pad_types.h',
    source/'rpcs3/Emu/Io/ps_move_data.cpp',source/'rpcs3/Emu/Cell/Modules/cellPad.cpp',
    *(source/p for p in recipe.TARGETS)]
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
before={str(p):sha(p) for p in watched}
native=(source/'rpcs3/Emu/Cell/Modules/cellPad.cpp').read_text()
def exact(start,end):
    assert native.count(start)==1 and native.count(end)==1
    return native[native.index(start):native.index(end,native.index(start))]
clear=exact('void clear_pad_buffer(', 'error_code cellPadClearBuf(')
get_data=exact('void pad_get_data(', 'error_code cellPadGetData(')
(evidence/'actual-clear-pad-buffer.cpp').write_text(clear)
(evidence/'actual-pad-get-data.cpp').write_text(get_data)
(evidence/'tested-native-input-profile.cpp').write_bytes((exp/'native_input_profile.cpp').read_bytes())
profile=(exp/'native_input_profile.cpp').read_text()
assert 'object.m_pads[i]=make_pad_v1(static_cast<std::uint32_t>(i));' in profile
print('Exact actual Native pad_get_data SHA256',hashlib.sha256(get_data.encode()).hexdigest(),flush=True)
with tempfile.TemporaryDirectory(prefix='rpcs3-pad-first-read-') as td:
    overlay=Path(td)
    for root in ('Utilities','rpcs3'):
        for original in (source/root).rglob('*'):
            if not original.is_file() or original.suffix not in ('.h','.hpp','.inl'):continue
            target=overlay/original.relative_to(source);target.parent.mkdir(parents=True,exist_ok=True)
            shutil.copyfile(original,target)
    recipe.apply(source,overlay)
    entry=next(e for e in commands if e['file'].endswith('/emucap/emucap_rpcs3.cpp'))
    raw=shlex.split(entry['command']);compiler=raw.pop(0);flags=[];i=0
    while i<len(raw):
        flag=raw[i]
        if flag in ('-o','-c','-MF','-MT','-MQ'):i+=2;continue
        if flag in ('-MD','-MMD') or flag.startswith('@'):i+=1;continue
        flags.append(flag);i+=1
    flags=['-I'+str(overlay),'-I'+str(overlay/'rpcs3'),'-I'+str(exp),'-I'+str(adapter/'host'),
        *flags,'-DEMUCAP_RPCS3_PRIVATE_INPUT=1','-O1','-fno-lto','-ffunction-sections','-fdata-sections']
    unit=overlay/'fixture.cpp'
    prefix=r'''
#include "stdafx.h"
#include "Emu/Cell/PPUModule.h"
#include "Emu/Cell/Modules/cellPad.h"
#include "native_input_profile.h"
#include <atomic>
#include <iostream>
namespace logs {registerer::registerer(channel&) {}}
namespace fixture {
// Only external ownership/permission/producer seams are supplied by the fixture.
// Pad, PadInfo, pad_info, CellPadData, factory and getter body remain actual.
struct PadAccess {
    std::array<std::shared_ptr<Pad>,7> pads;
    PadInfo info;
    auto& GetPads(){return pads;}
    auto& GetInfo(){return info;}
} thread;
pad_info config;
struct FxoAccess {template<class T> T& get(){static_assert(std::is_same_v<T,pad_info>);return config;}} fxo;
FxoAccess* g_fxo=&fxo;
namespace pad {PadAccess* get_pad_thread(){return &thread;}}
bool is_input_allowed(){return true;}
std::atomic<bool> g_emucap_pad_active=false;
std::atomic<u32> g_emucap_pad_digital1=0,g_emucap_pad_digital2=0;
'''
    unit.write_text(prefix+clear+'\n'+get_data+'\n}\n#include "'+str(here/'private_pad_native_test.cpp')+'"\n')
    shutil.copyfile(unit,evidence/'fixture.cpp')
    helper=overlay/'input.o';move=overlay/'move.o';binary=overlay/'check'
    for cpp,obj in [(exp/'native_input_profile.cpp',helper),(source/'rpcs3/Emu/Io/ps_move_data.cpp',move)]:
        subprocess.run([compiler,*flags,'-c',str(cpp),'-o',str(obj)],cwd=entry['directory'],check=True)
    subprocess.run([compiler,*flags,str(unit),str(helper),str(move),'-Wl,--gc-sections',
        '-latomic','-lpthread','-o',str(binary)],cwd=entry['directory'],check=True)
    result=subprocess.run([str(binary)])
assert before=={str(p):sha(p) for p in watched},'SDK/cache source changed'
(evidence/'inputs.json').write_text(json.dumps(before,indent=2)+'\n')
print('Real Native Pad/Move constructors + actual out-of-line factory + exact get-data body; external seams only; SDK/cache unchanged',flush=True)
raise SystemExit(result.returncode)
PY
