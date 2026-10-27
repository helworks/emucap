"""Execute actual wait bodies with native-call counters; never mutate work cache.

--prepared extracts frozen cache bodies for RED. Default applies the production
recipes to a TEMP pin fixture, then extracts and executes those exact bodies.
"""
import argparse,ast,hashlib,os,subprocess,tempfile
from pathlib import Path
here=Path(__file__).resolve().parent;host=here.parent/'host'
source=here.parent/'work/xenia-canary'
ap=argparse.ArgumentParser();ap.add_argument('--prepared',action='store_true')
ap.add_argument('--evidence-dir',type=Path);args=ap.parse_args()
def function(text,signature):
    begin=text.index(signature);start=text.index('{',begin);end=start+1;depth=1
    while depth:
        if text[end]=='{':depth+=1
        elif text[end]=='}':depth-=1
        end+=1
    return text[begin:end]
with tempfile.TemporaryDirectory(prefix='xenia-wait-guard-') as tmp:
    frozen_paths=[source/'src/xenia/kernel'/p for p in ['xobject.cc','xiocompletion.cc','xboxkrnl/xboxkrnl_io.cc','xboxkrnl/xboxkrnl_threading.cc']]
    frozen_paths.append(source/'build/bin/Linux/Release/xenia_canary')
    frozen_before={p:(hashlib.sha256(p.read_bytes()).hexdigest(),p.stat().st_mtime_ns) for p in frozen_paths}
    root=source if args.prepared else Path(tmp)/'pin'
    if not args.prepared:
        paths=set()
        for name in ['apply-hooks.py','apply-det-hooks.py','apply-scheduler-hooks.py']:
            for node in ast.walk(ast.parse((host/name).read_text())):
                if not isinstance(node,ast.Constant) or not isinstance(node.value,str):continue
                p=node.value
                if '\n' in p:continue
                if p.startswith('src/xenia/') and '/app/emucap/' not in p and p.endswith(('.h','.cc','.inl','.txt')):paths.add(p)
                elif p.startswith(('cpu/','kernel/','gpu/','base/')) and p.endswith(('.h','.cc','.inl')):paths.add('src/xenia/'+p)
        for p in sorted(paths):
            target=root/p;target.parent.mkdir(parents=True,exist_ok=True)
            target.write_bytes(subprocess.check_output(['git','-C',str(source),'show','HEAD:'+p]))
        (root/'src/xenia/app/emucap').mkdir(parents=True,exist_ok=True)
        for name in ['apply-hooks.py','apply-det-hooks.py']:
            subprocess.run(['python3',str(host/name)],cwd=root,check=True)
        checked=list(root.rglob('*'));before={p:(p.read_bytes(),p.stat().st_mtime_ns) for p in checked if p.is_file()}
        subprocess.run(['python3',str(host/'apply-scheduler-hooks.py')],cwd=root,check=True)
        assert all((p.read_bytes(),p.stat().st_mtime_ns)==v for p,v in before.items()),'reapply changed TEMP inputs'
    obj=(root/'src/xenia/kernel/xobject.cc').read_text()
    io=(root/'src/xenia/kernel/xiocompletion.cc').read_text()
    exports=(root/'src/xenia/kernel/xboxkrnl/xboxkrnl_io.cc').read_text()
    snippets=[function(obj,s) for s in ['static uint64_t EmucapWaitDuration(',
        'static X_STATUS EmucapFinishWait(','X_STATUS XObject::Wait(',
        'X_STATUS XObject::WaitMultiple(','X_STATUS XObject::SignalAndWait(']]
    if 'static bool EmucapModeledWait(' in obj:snippets.insert(0,function(obj,'static bool EmucapModeledWait('))
    snippets += [function(io,'bool XIOCompletion::WaitForNotification('),
                 function(exports,'dword_result_t NtRemoveIoCompletion_entry(')]
    thread_source=(root/'src/xenia/kernel/xboxkrnl/xboxkrnl_threading.cc').read_text()
    # Execute exact entry preambles ending BEFORE the fixed arrays/lookups.
    # The marker tail represents reaching those operations; release assertions
    # are disabled so only actual new runtime guards can reject invalid counts.
    for signature in ['dword_result_t KeWaitForMultipleObjects_entry(',
                      'uint32_t xeNtWaitForMultipleObjectsEx(']:
        actual=function(thread_source,signature)
        prefix=actual[:actual.index('  object_ref<XObject> objects[64];')]
        snippets.append(prefix+'  ++hle_tail;return X_STATUS_SUCCESS;\n}')
    if args.evidence_dir:
        args.evidence_dir.mkdir(parents=True,exist_ok=True)
        for name,content in [('xobject.cc',obj),('xiocompletion.cc',io),
                ('xboxkrnl_io.cc',exports),('xboxkrnl_threading.cc',thread_source)]:
            (args.evidence_dir/name).write_text(content)
    for part in snippets:print('actual wait body SHA256',hashlib.sha256(part.encode()).hexdigest(),flush=True)
    text=r'''
#include "emucap_xenia_scheduler.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <queue>
using X_STATUS=uint32_t;using dword_result_t=uint32_t;using dword_t=uint32_t;
using lpdword_t=uint32_t*;using lpqword_t=uint64_t*;template<class T>using pointer_t=T*;
constexpr X_STATUS X_STATUS_SUCCESS=0,X_STATUS_TIMEOUT=0x102,X_STATUS_USER_APC=0xc0,
 X_STATUS_ABANDONED_WAIT_0=0x80,X_STATUS_UNSUCCESSFUL=0xc0000001,
 X_STATUS_INVALID_PARAMETER=0xc000000d,X_STATUS_NOT_SUPPORTED=0xc00000bb,
 X_STATUS_INVALID_HANDLE=0xc0000008;
unsigned native_calls=0,handles=0,timeouts=0,apcs=0,hle_tail=0;
namespace xe {template<class T>using be=T;}
struct X_KWAIT_BLOCK{};
uint64_t TimeoutTicksToMs(uint64_t){++timeouts;return 1;}
struct Clock{
 static uint64_t QueryGuestSystemTime(){return 133485408000000000ull+emucap_xenia::Scheduler::Global().Now()*10;}
 static uint64_t ScaleGuestDurationMillis(uint64_t v){++timeouts;return v;}
};
namespace xe::threading {
struct WaitHandle{};
enum class WaitResult{kSuccess,kUserCallback,kTimeout,kAbandoned,kFailed};
WaitResult Wait(WaitHandle*,bool,std::chrono::milliseconds){++native_calls;return WaitResult::kTimeout;}
WaitResult WaitAll(WaitHandle**,size_t,bool,std::chrono::milliseconds){++native_calls;return WaitResult::kTimeout;}
std::pair<WaitResult,uint32_t> WaitAny(WaitHandle**,size_t,bool,std::chrono::milliseconds){++native_calls;return {WaitResult::kTimeout,0};}
WaitResult SignalAndWait(WaitHandle*,WaitHandle*,bool,std::chrono::milliseconds){++native_calls;return WaitResult::kTimeout;}
void MaybeYield(){}
}
namespace threading=xe::threading;
struct ThreadState{void* context(){return nullptr;}};
struct XThread{
 static XThread* GetCurrentThread(){static XThread t;return &t;}
 uint32_t thread_id(){return 1;}ThreadState* thread_state(){static ThreadState t;return &t;}
 void BoostOnWake(uint32_t){}
};
namespace xboxkrnl{void xeProcessUserApcs(void*){++apcs;}}
struct XObject{
 enum class Type{Event,Semaphore,Mutant,Timer,Thread,Other};Type kind=Type::Other;
 threading::WaitHandle handle;bool supported=true;unsigned callbacks=0;
 virtual ~XObject()=default;Type type(){return kind;}
 threading::WaitHandle* GetWaitHandle(){++handles;return supported?&handle:nullptr;}
 void WaitCallback(){++callbacks;}uint32_t priority_increment(){return 0;}
 X_STATUS Wait(uint32_t,uint32_t,uint32_t,uint64_t*);
 static X_STATUS WaitMultiple(uint32_t,XObject**,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t*);
 static X_STATUS SignalAndWait(XObject*,XObject*,uint32_t,uint32_t,uint32_t,uint64_t*);
};
struct XEvent:XObject{
 XEvent(){kind=Type::Event;}
 void Set(uint32_t,bool){emucap_xenia::Scheduler::Global().Set(reinterpret_cast<uintptr_t>(this),1);}
};
struct XSemaphore:XObject{bool ReleaseSemaphore(int32_t,void*){return true;}};
struct XMutant:XObject{
 XMutant(){kind=Type::Mutant;}
 X_STATUS ReleaseMutant(uint32_t,bool,bool){return 0xc0000046;}
};
struct XIOCompletion{
 struct IONotification{uint32_t key_context,apc_context,status,num_bytes;};
 std::unique_ptr<threading::WaitHandle> notification_semaphore_=std::make_unique<threading::WaitHandle>();
 std::mutex notification_lock_;std::queue<IONotification> notifications_;
 bool WaitForNotification(uint64_t,IONotification*);
};
void* io_port=nullptr;
struct Table{template<class T>T* LookupObject(uint32_t){return static_cast<T*>(io_port);}};
struct Kernel{Table* object_table(){static Table t;return &t;}};
Kernel* kernel_state(){static Kernel k;return &k;}
struct X_IO_STATUS_BLOCK{uint32_t status,information;};
#define assert_false(v) assert(!(v))
#define assert_not_null(v) assert((v)!=nullptr)
#define assert_true(v) ((void)0)
ACTUAL_BODIES
unsigned checks=0;
void check(bool yes,const char* what){++checks;if(!yes){std::fprintf(stderr,"FAIL %s native=%u handles=%u timeout-conversions=%u\n",what,native_calls,handles,timeouts);std::abort();}}
int main(int argc,char**argv){
 bool det=argc<2 || std::strcmp(argv[1],"legacy");
 bool owns=argc<2 || std::strcmp(argv[1],"no-owner");
 setenv("EMUCAP_XENIA_DETERMINISTIC",det?"1":"0",1);
 auto& s=emucap_xenia::Scheduler::Global();
 if(det&&owns){s.Register(1,0,8,true);s.Enter(1);}
 XObject unknown,nohandle;nohandle.supported=false;
 XEvent a,b,signal;
 auto key=[](XObject* p){return reinterpret_cast<uintptr_t>(p);};
 s.CreateObject(key(&a),emucap_xenia::Scheduler::ObjectKind::AutoEvent,0);
 s.CreateObject(key(&b),emucap_xenia::Scheduler::ObjectKind::AutoEvent,1);
 s.CreateObject(key(&signal),emucap_xenia::Scheduler::ObjectKind::AutoEvent,0);
 uint64_t zero=0,relative=uint64_t(-50),absolute=Clock::QueryGuestSystemTime()+50;
 if(det&&owns){
  for(auto timeout:{static_cast<uint64_t*>(nullptr),&zero,&relative,&absolute}){
   check(unknown.Wait(0,0,0,timeout)==X_STATUS_NOT_SUPPORTED,"unknown single is unsupported");
   check(nohandle.Wait(0,0,0,timeout)==X_STATUS_NOT_SUPPORTED,"no native handle is unsupported");
   for(uint32_t all_or_any:{0u,1u}){
    XObject* mixed[]={&a,&unknown,&b};
    check(XObject::WaitMultiple(3,mixed,all_or_any,0,0,0,timeout)==X_STATUS_NOT_SUPPORTED,"mixed multi unsupported");
    check(s.Value(key(&b))==1 && b.callbacks==0,"multi validation is atomic");
   }
   check(XObject::SignalAndWait(&signal,&unknown,0,0,0,timeout)==X_STATUS_NOT_SUPPORTED,"signal/wait unknown unsupported");
   check(s.Value(key(&signal))==0,"unsupported signal/wait did not signal");
  }
  check(native_calls==0 && handles==0 && timeouts==0,"unsupported never enters native wait/deadline");
  XObject stale;
  s.CreateObject(key(&stale),emucap_xenia::Scheduler::ObjectKind::AutoEvent,1);
  check(stale.Wait(0,0,0,&zero)==X_STATUS_NOT_SUPPORTED,"registered key does not authorize unsupported type");
  check(s.Value(key(&stale))==1,"unsupported type not consumed");
  check(XObject::SignalAndWait(&signal,&stale,0,0,0,&zero)==X_STATUS_NOT_SUPPORTED,"unsupported type preflight before signal");
  check(s.Value(key(&signal))==0,"unsupported type did not signal");
  XObject* stalepair[]={&a,&stale};
  check(XObject::WaitMultiple(2,stalepair,0,0,0,0,&zero)==X_STATUS_NOT_SUPPORTED,"multi unsupported registered type");
  check(XObject::SignalAndWait(&unknown,&b,0,0,0,&zero)==X_STATUS_NOT_SUPPORTED,"unregistered signal rejected");
  check(XObject::SignalAndWait(nullptr,&b,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"null signal rejected");
  check(XObject::SignalAndWait(&signal,nullptr,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"null wait rejected");
  XObject* pair[]={&a,&b};
  check(XObject::WaitMultiple(2,pair,1,0,0,0,&zero)==1,"modeled wait-any index");
  check(b.callbacks==1 && s.Value(key(&b))==0,"modeled wait-any consumes once");
  s.Set(key(&a),1);s.Set(key(&b),1);
  check(XObject::WaitMultiple(2,pair,0,0,0,0,&zero)==0,"modeled wait-all");
  check(a.callbacks==1 && b.callbacks==2,"modeled wait-all callbacks");
  auto before=s.Now();check(a.Wait(0,0,0,&relative)==X_STATUS_TIMEOUT,"modeled virtual timeout");
  check(s.Now()==before+5 && native_calls==0,"timeout charged only logical clock");
  s.Set(key(&b),1);
  check(XObject::SignalAndWait(&signal,&b,0,0,0,&zero)==0,"modeled signal/wait");
  check(s.Value(key(&signal))==1 && b.callbacks==3,"modeled signal/wait effects");
  XMutant not_owned;s.CreateObject(key(&not_owned),emucap_xenia::Scheduler::ObjectKind::Mutant,1);
  s.Set(key(&b),1);auto prior_callbacks=b.callbacks;
  check(XObject::SignalAndWait(&not_owned,&b,0,0,0,&zero)==0xc0000046,"mutant release error propagated");
  check(s.Value(key(&b))==1 && b.callbacks==prior_callbacks,"failed release did not wait/consume");
  check(XObject::WaitMultiple(0,pair,0,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"zero wait count");
  check(XObject::WaitMultiple(65,pair,0,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"oversize wait count");
  check(XObject::WaitMultiple(2,pair,2,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"invalid wait type");
  check(XObject::WaitMultiple(1,nullptr,0,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"null wait array");
  XObject* nullpair[]={nullptr};
  check(XObject::WaitMultiple(1,nullpair,0,0,0,0,&zero)==X_STATUS_INVALID_PARAMETER,"null object");
  uint32_t slots[2]{};
  for(uint32_t count:{0u,65u}){
   check(KeWaitForMultipleObjects_entry(count,slots,0,0,0,0,nullptr,nullptr)==X_STATUS_INVALID_PARAMETER,"Ke count before array");
   check(xeNtWaitForMultipleObjectsEx(count,slots,0,0,0,nullptr)==X_STATUS_INVALID_PARAMETER,"internal Nt count before array");
  }
  check(KeWaitForMultipleObjects_entry(1,slots,2,0,0,0,nullptr,nullptr)==X_STATUS_INVALID_PARAMETER,"Ke type before array");
  check(xeNtWaitForMultipleObjectsEx(1,slots,2,0,0,nullptr)==X_STATUS_INVALID_PARAMETER,"internal Nt type before array");
  check(KeWaitForMultipleObjects_entry(1,nullptr,0,0,0,0,nullptr,nullptr)==X_STATUS_INVALID_PARAMETER,"Ke null list before lookup");
  check(xeNtWaitForMultipleObjectsEx(1,nullptr,0,0,0,nullptr)==X_STATUS_INVALID_PARAMETER,"internal Nt null list before lookup");
  check(hle_tail==0,"invalid HLE calls never reached arrays/lookups");
  check(KeWaitForMultipleObjects_entry(1,slots,0,0,0,0,nullptr,nullptr)==0,"valid Ke preamble unchanged");
  check(xeNtWaitForMultipleObjectsEx(1,slots,0,0,0,nullptr)==0 && hle_tail==2,"valid internal Nt preamble unchanged");
  XIOCompletion port;io_port=&port;XIOCompletion::IONotification notification{};
  check(NtRemoveIoCompletion_entry(1,nullptr,nullptr,nullptr,&zero)==X_STATUS_NOT_SUPPORTED,"guest IO wait unsupported not timeout");
  bool rejected=false;try{port.WaitForNotification(0,&notification);}catch(const std::logic_error&){rejected=true;}
  check(rejected,"direct IO wait fails explicitly");
  check(native_calls==0 && handles==0 && timeouts==0,"all deterministic paths avoid native deadline");
  s.Exit(1);
 }else{
  check(unknown.Wait(0,0,0,&zero)==X_STATUS_TIMEOUT,"legacy/native-host single unchanged");
  XObject* pair[]={&unknown,&a};
  check(XObject::WaitMultiple(2,pair,0,0,0,0,&zero)==X_STATUS_TIMEOUT,"legacy/native-host all unchanged");
  check(XObject::WaitMultiple(2,pair,1,0,0,0,&zero)==X_STATUS_TIMEOUT,"legacy/native-host any unchanged");
  check(XObject::SignalAndWait(&unknown,&a,0,0,0,&zero)==X_STATUS_TIMEOUT,"legacy/native-host signalwait unchanged");
  XIOCompletion port;io_port=&port;
  check(NtRemoveIoCompletion_entry(1,nullptr,nullptr,nullptr,&zero)==X_STATUS_TIMEOUT,"legacy/native-host IO unchanged");
  check(native_calls==5,"all legacy/native-host waits reached native stub");
 }
 std::printf("xenia_wait_failclosed: %u checks PASS (%s)\n",checks,argc>1?argv[1]:"deterministic");
}
'''.replace('ACTUAL_BODIES','\n'.join(snippets))
    cpp=Path(tmp)/'test.cpp';exe=Path(tmp)/'test';cpp.write_text(text)
    if args.evidence_dir:(args.evidence_dir/'native-extracted.cpp').write_text(text)
    subprocess.run([os.environ.get('CXX','clang++'),'-std=c++17','-Wall','-Wextra',
        '-Wno-unused-parameter','-Wno-unused-variable','-Werror','-pthread',
        '-I'+str(host),str(cpp),'-o',str(exe)],check=True)
    for mode in ['deterministic','legacy','no-owner']:subprocess.run([str(exe),mode],check=True)
    assert all((hashlib.sha256(p.read_bytes()).hexdigest(),p.stat().st_mtime_ns)==v for p,v in frozen_before.items()),'prepared9 cache mutated'
    print('prepared9 source+binary hashes/mtimes UNCHANGED',flush=True)
