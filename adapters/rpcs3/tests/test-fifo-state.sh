#!/bin/bash
set -euo pipefail
test -f /.dockerenv || { echo 'run in project Docker' >&2;exit 2; }
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=$(mktemp -d /tmp/rpcs3-fifo-state.XXXXXX)
trap 'rm -rf "$OUT"' EXIT
python3 - "$HERE" "$OUT" "${1:-}" <<'PY'
from pathlib import Path
import hashlib,importlib,json,os,re,shlex,subprocess,sys
here,out=map(Path,sys.argv[1:3]);adapter=here.parent;source=adapter/'work/rpcs3';build=source/'build-emucap'
sys.dont_write_bytecode=True;sys.path.insert(0,str(adapter/'experimental'))
hooks=importlib.import_module('apply-fifo-state-hooks')
files=[adapter/'host/emucap_rpcs3_fifo_state.h',adapter/'host/emucap_rpcs3_fifo_state.cpp',Path(hooks.__file__),here/'fifo_state_test.cpp',here/'test-fifo-state.sh',
       adapter/'experimental/overlay_files.py',adapter/'experimental/scheduler.h',source/hooks.HEADER,
       source/'rpcs3/Emu/RSX/RSXFIFO.cpp',source/'rpcs3/Emu/RSX/RSXThread.h',source/'rpcs3/Emu/RSX/RSXThread.cpp',
       source/'rpcs3/Emu/RSX/Core/RSXIOMap.hpp',source/'rpcs3/Emu/CPU/CPUThread.h',source/'rpcs3/Emu/Cell/lv2/sys_rsx.h',
       source/'Utilities/mutex.cpp',build/'build.ninja',build/'CMakeCache.txt']
before={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in files}
overlay=out/'overlay';header=overlay/hooks.HEADER;header.parent.mkdir(parents=True)
prior=(source/hooks.HEADER).read_bytes()+b'\r\n// foreign FIFO owner EOF remains byte-exact\r\n'
header.write_bytes(prior);hooks.apply(source,overlay)
patched=header.read_bytes();assert hooks.unpatch(patched.decode()).encode()==prior,'prior EOF/native fields changed'
mtime=header.stat().st_mtime_ns;hooks.apply(source,overlay)
assert header.read_bytes()==patched and header.stat().st_mtime_ns==mtime,'FIFO overlay not idempotent'
def tree(path):
    if not path.exists():return {}
    return {str(p.relative_to(path)):(('link',os.readlink(p)) if p.is_symlink() else ('file',hashlib.sha256(p.read_bytes()).hexdigest(),p.stat().st_mtime_ns) if p.is_file() else ('dir',)) for p in path.rglob('*')}
guards=0
def reject(destination,foreign=None):
    global guards
    old=tree(destination);external=tree(foreign) if foreign else None
    try:hooks.apply(source,destination)
    except (SystemExit,OSError,RuntimeError):pass
    else:raise AssertionError('unsafe FIFO output accepted: '+str(destination))
    assert tree(destination)==old and (foreign is None or tree(foreign)==external),'failed preflight mutated overlay/external files'
    guards+=1
for kind in ('leaf','directory','hardlink'):
    destination=out/('negative-'+kind);target=destination/hooks.HEADER;target.parent.mkdir(parents=True)
    foreign=out/('outside-'+kind);foreign.mkdir();sentinel=foreign/'RSXFIFO.h';sentinel.write_bytes(prior)
    if kind=='leaf':target.symlink_to(sentinel)
    elif kind=='directory':target.parent.rmdir();target.parent.symlink_to(foreign,target_is_directory=True)
    else:os.link(sentinel,target)
    reject(destination,foreign)
reject(Path('/tmp'));alias=out/'tmp-alias';alias.symlink_to('/tmp',target_is_directory=True);reject(alias)
for destination,native in ((out/'fake-sdk/overlay',out/'fake-sdk'),(out,out/'fake-sdk'),(out,out)):
    try:hooks.TemporaryOverlay(destination,native)
    except SystemExit:guards+=1
    else:raise AssertionError('source/output overlap accepted')
print('FIFO overlay:',guards,'path negatives PASS; prior EOF bytes + idempotent mtime PASS',flush=True)
ninja=(build/'build.ninja').read_text();key='build rpcs3/Emu/CMakeFiles/rpcs3_emu.dir/RSX/RSXFIFO.cpp.o: ';assert ninja.count(key)==1
settings=dict(re.findall(r'^  (DEFINES|FLAGS|INCLUDES) = (.*)$',ninja.split(key,1)[1].split('\n\n',1)[0],re.M));assert len(settings)==3
compiler=re.search(r'^CMAKE_CXX_COMPILER:[^=]+=(.*)$',(build/'CMakeCache.txt').read_text(),re.M).group(1)
flags=['-I'+str(adapter/'host'),'-I'+str(adapter/'experimental'),'-I'+str(overlay/'rpcs3')]
for key in ('DEFINES','FLAGS','INCLUDES'):flags+=shlex.split(settings[key])
flags+=['-O1','-UNDEBUG','-fno-lto','-ffunction-sections','-fdata-sections']
def run(args,**kwargs):return subprocess.run(args,cwd=out,check=True,**kwargs)
vfs=out/'native-vfs.json'
vfs.write_text(json.dumps({'version':0,'roots':[{'type':'file','name':str(source/hooks.HEADER),'external-contents':str(header)}]}))
nativeflags=[*flags,'-ivfsoverlay',str(vfs)]
run([compiler,'--version'])
standalone=out/'header.cpp';standalone.write_text('#include "stdafx.h"\n#include "Emu/RSX/RSXFIFO.h"\nstatic_assert(sizeof(rsx::FIFO::FIFO_control)==1088);static_assert(alignof(rsx::FIFO::FIFO_control)==64);\n')
if sys.argv[3]!='--fixture-only':
    run([compiler,*nativeflags,'-fsyntax-only',str(standalone)]);print('actual full FIFO header/layout syntax PASS',flush=True)
    run([compiler,*nativeflags,'-fsyntax-only',str(source/'rpcs3/Emu/RSX/RSXFIFO.cpp')]);print('actual full RSXFIFO.cpp + friend-only header syntax PASS',flush=True)
    run([compiler,*nativeflags,'-fsyntax-only',str(adapter/'host/emucap_rpcs3_fifo_state.cpp')]);print('actual full SDK typed FIFO reader syntax PASS',flush=True)
# Test-only methods/friend change access, never data/layout. The production
# overlay above has ONLY NativeAccess friend and no test accessor.
fixture_header=out/'fixture-RSXFIFO.h';fixture_header.write_bytes(patched.replace(hooks.FRIEND.encode(),(hooks.FRIEND+'\n\t\t\tfriend struct emucap_rpcs3::fifo_state::TestAccess;').encode()).replace(hooks.FORWARD.encode(),(hooks.FORWARD+'namespace emucap_rpcs3::fifo_state { struct TestAccess; }\n').encode()))
cpu_header=source/'rpcs3/Emu/CPU/CPUThread.h';cpu_text=cpu_header.read_text();anchor='class cpu_thread\n{\npublic:';assert cpu_text.count(anchor)==1
fixture_cpu=out/'fixture-CPUThread.h';fixture_cpu.write_text(cpu_text.replace(anchor,anchor+'\n static void emucap_fifo_fixture_bind(cpu_thread* cpu){g_tls_this_thread=cpu;}',1))
fixture_vfs=out/'fixture-vfs.json';fixture_vfs.write_text(json.dumps({'version':0,'roots':[
 {'type':'file','name':str(source/hooks.HEADER),'external-contents':str(fixture_header)},
 {'type':'file','name':str(header),'external-contents':str(fixture_header)},
 {'type':'file','name':str(cpu_header),'external-contents':str(fixture_cpu)}]}))
native=(source/'rpcs3/Emu/RSX/RSXFIFO.cpp').read_text();start=native.index('\t\tFIFO_control::FIFO_control(');end=native.index('\n\t\tu32 FIFO_control::translate_address',start);ctor=native[start:end]
thread=(source/'rpcs3/Emu/RSX/RSXThread.cpp').read_text();start=thread.index('\trsx_iomap_table::rsx_iomap_table() noexcept');end=thread.index('\n\tu32 get_address(',start);iomap_ctor=thread[start:end]
preamble=r'''#include "stdafx.h"
#include "emucap_rpcs3_fifo_state.h"
#include "Emu/CPU/CPUThread.h"
#include "Emu/RSX/Core/RSXIOMap.hpp"
#include "Emu/RSX/RSXFIFO.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include <cstddef>
#include <mutex>
#include <span>
#include <source_location>
#include <unistd.h>
// Controlled renderer/CPU fixture, NOT a native RSX runtime/lease proof.
cpu_thread::cpu_thread(u32 value):id(value){}
cpu_thread::~cpu_thread()=default;
thread_local cpu_thread* cpu_thread::g_tls_this_thread=nullptr;
void cpu_thread::dump_all(std::string&)const{std::abort();}
void cpu_thread::dump_regs(std::string&,std::any&)const{std::abort();}
std::string cpu_thread::dump_callstack()const{std::abort();}
std::vector<std::pair<u32,u32>> cpu_thread::dump_callstack_list()const{std::abort();}
void cpu_thread::dump_misc(std::string&,std::any&)const{std::abort();}
void cpu_thread::cpu_wait(bs_t<cpu_flag>){std::abort();}
namespace rsx {
class thread:public cpu_thread {
public:RsxDmaControl* ctrl=nullptr;rsx_iomap_table iomap_table;std::unique_ptr<FIFO::FIFO_control> fifo_ctrl;
thread():cpu_thread(0x55000000){}void cpu_task()override{std::abort();}
};
thread* fixture_renderer=nullptr;thread* get_current_renderer(){return fixture_renderer;}
'''+iomap_ctor+'\nnamespace FIFO {\n'+ctor+'\n}\n}\n'+r'''
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
namespace fmt {[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-noreturn"
void atomic_wait_engine::notify_one(const void*){std::abort();}
void atomic_wait_engine::notify_all(const void*){std::abort();}
void atomic_wait_engine::wait(const void*,u32,u64,atomic_wait::info*){std::abort();}
#pragma clang diagnostic pop
'''
body=(adapter/'host/emucap_rpcs3_fifo_state.cpp').read_text();body=body[body.index('namespace emucap_rpcs3::fifo_state {'):]
unit=out/'fixture.cpp';unit.write_text(preamble+'\n'+body+'\n#include "'+str(here/'fifo_state_test.cpp')+'"\n')
fixtureflags=[*flags,'-ivfsoverlay',str(fixture_vfs)]
link=[str(source/'Utilities/mutex.cpp'),'-Wl,--gc-sections','-latomic','-pthread']
run([compiler,*fixtureflags,str(unit),*link,'-o',str(out/'test')])
for mode in ('normal','null','swap','p1'):run([str(out/'test'),mode])
# Meaningful RED: drop exactly the post-verifier actual query in a TEMP copy.
# The actual FINAL Core-release regression must fail with identities unchanged.
anchor='    if(!actual())return false;\n    if(!ok){error=why.empty()?';assert body.count(anchor)==1
mutant=out/'missing-post-query.cpp';mutant.write_text(preamble+'\n'+body.replace(anchor,'    if(!ok){error=why.empty()?',1)+'\n#include "'+str(here/'fifo_state_test.cpp')+'"\n')
run([compiler,*fixtureflags,str(mutant),*link,'-o',str(out/'mutant')])
red=subprocess.run([str(out/'mutant'),'p1'],cwd=out,capture_output=True,text=True)
assert red.returncode!=0 and 'LAST true callback releasing actual Core' in red.stderr,red.stdout+red.stderr
print('P1 sensitivity RED PASS: missing FINAL post-query rejected:',red.stderr.strip(),flush=True)
assert all(hashlib.sha256(Path(p).read_bytes()).hexdigest()==h for p,h in before.items()),'native/header/helper/cache input changed'
evidence=adapter.parents[2]/'evidence/continuation-linux';evidence.mkdir(exist_ok=True,parents=True)
(evidence/'rpcs3-fifo-state-fixture.cpp').write_bytes(unit.read_bytes())
receipt={'input_sha256':before,'compiler':compiler,'flags':flags,'fixture_sha256':hashlib.sha256(unit.read_bytes()).hexdigest(),
 'fifo_ctor_sha256':hashlib.sha256(ctor.encode()).hexdigest(),'iomap_ctor_sha256':hashlib.sha256(iomap_ctor.encode()).hexdigest(),
 'overlay_sha256':hashlib.sha256(patched).hexdigest(),'note':'Controlled renderer/CPU ctor, actual FIFO/control/map types, native FIFO+IO-map ctor bodies and genuine mutex/Core delegate. NOT LIVE native RSX/Core-sidecar provider or retained-producer proof.'}
(evidence/'rpcs3-fifo-state-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print('SHA256',len(before),'native/helper/cache inputs unchanged; fresh /tmp compile only, no SourceCache objects',flush=True)
PY
