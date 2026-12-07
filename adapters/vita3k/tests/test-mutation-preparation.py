"""Real Vita write/input bodies and cache invalidation chain with explicit Native shells.

The JIT range-mark and halt bodies, atomic/Boost types, CPU/kernel dispatch,
journal and memory guard are real sources. RAM/thread shells and before/after
CPU faults are fixtures. No Guest or Native binary qualification.
"""
from pathlib import Path
import argparse,hashlib,json,os,subprocess,tempfile
root=Path(__file__).resolve().parents[1]
up=root/'work/Vita3K'
ap=argparse.ArgumentParser()
ap.add_argument('--source',type=Path,default=root/'host/emucap_vita3k.cpp')
ap.add_argument('--report',type=Path)
args=ap.parse_args()
source=args.source.read_text()
def between(text,start,end):
    a=text.index(start);b=text.index(end,a);return text[a:b]
constructor=between(source,'\tVitaBackend(EmuEnvState&','\n\tstd::string system()')
buttons=between(source,'\tvoid set_buttons(uint64_t mask)','\n\tvoid cpu_state(')
button_table=between(source,'struct Button {','\nstd::mutex g_frame_mutex')
enabled=between(source,'bool replay_enabled()','\nuint64_t witness(')
kernel=(up/'vita3k/kernel/src/kernel.cpp').read_text()
cpu=(up/'vita3k/cpu/src/cpu.cpp').read_text()
dyn=(up/'vita3k/cpu/src/dynarmic_cpu.cpp').read_text()
a32=(up/'external/dynarmic/src/dynarmic/backend/x64/a32_interface.cpp').read_text()
kbody=between(kernel,'void KernelState::invalidate_jit_cache(','\nuint64_t KernelState::process_time_at')
cbody=between(cpu,'void invalidate_jit_cache(CPUState &','\nstd::string disassemble(')
dbody=between(dyn,'void DynarmicCPU::invalidate_jit_cache(','\nvoid DynarmicCPU::clear_exclusive')
jbody=between(a32,'    void InvalidateCacheRange(','\n    void Reset(')
hbody=between(a32,'    void HaltExecution(HaltReason hr)','\n    void ClearHalt(')
run=between(a32,'    HaltReason Run()','\n    HaltReason Step()')
step=between(a32,'    HaltReason Step()','\n    void ClearCache()')
for body,execute in [(run,'block_of_code.RunCode'),(step,'block_of_code.StepCode')]:
    assert body.index('PerformRequestedCacheInvalidation')<body.index('is_executing = true')<body.index(execute)
assert 'RunCode' not in jbody+hbody and 'StepCode' not in jbody+hbody
preamble=r'''
#include "emucap_vita_replay.h"
#include "emucap_vita_memory.h"
#include "emucap_vita_scheduler.h"
#include <dynarmic/common/atomic.h>
#include <dynarmic/interface/halt_reason.h>
#include <boost/icl/interval_set.hpp>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>
static thread_local bool native_allocation=false;
static int allocation_budget=-1;
void* operator new(std::size_t n) {
    if(!native_allocation&&allocation_budget>=0) {
        if(allocation_budget==0)throw std::bad_alloc();
        --allocation_budget;
    }
    if(void* p=std::malloc(n?n:1))return p;
    throw std::bad_alloc();
}
void operator delete(void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
using Address=uint32_t;
using Event=emucap_vita_replay::Event;
static_assert(std::is_nothrow_move_constructible_v<Event>);
static std::vector<Event> g_journal;
static uint64_t g_frames=5;
static bool g_replaying=false;
static std::atomic<bool> g_emucap_ctrl_engaged{false};
static std::atomic<uint32_t> g_emucap_ctrl_buttons{0};
static unsigned checks=0,failures=0,cpu_calls=0,guest_execution_calls=0;
static int fail_cpu=-1;
static bool fail_after=false,deny_after_last=false,journal_published_in_prepare=false;
static bool bytes_changed_at_invalidation=false;
struct Memory {static constexpr uint32_t base=0x81000000;std::array<uint8_t,128> bytes;};
static Memory* observed_memory=nullptr;
static void require(bool ok,const char* why) {
    ++checks;if(!ok){++failures;std::fprintf(stderr,"FAIL %s\n",why);}
}
namespace Atomic=Dynarmic::Atomic;
using HaltReason=Dynarmic::HaltReason;
struct NativeJit {
    std::mutex invalidation_mutex;
    boost::icl::interval_set<u32> invalid_cache_ranges;
    struct {u32 halt_reason=0;} jit_state;
    void Run(){++guest_execution_calls;}
    void Step(){++guest_execution_calls;}
'''
mid1=r'''
};
struct DynarmicCPU {
    NativeJit storage;
    NativeJit* jit=&storage;
    void invalidate_jit_cache(Address start,size_t length);
};
struct ObservedCPU {
    unsigned index;DynarmicCPU engine;unsigned completed=0;
    void invalidate_jit_cache(Address start,size_t length) {
        ++cpu_calls;
        journal_published_in_prepare|=!g_journal.empty();
        bytes_changed_at_invalidation|=observed_memory->bytes[16]!=0x19;
        struct NativeAllocation {bool old=native_allocation;NativeAllocation(){native_allocation=true;}~NativeAllocation(){native_allocation=old;}} scope;
        if(fail_cpu==int(index)&&!fail_after)throw std::runtime_error("injected before CPU cache mark");
        engine.invalidate_jit_cache(start,length);++completed;
        if(fail_cpu==int(index)&&fail_after)throw std::runtime_error("injected after CPU cache mark");
        if(deny_after_last&&index==3)allocation_budget=0;
    }
};
struct CPUState {ObservedCPU* cpu;};
struct Thread {std::unique_ptr<ObservedCPU> engine;std::unique_ptr<CPUState> cpu;};
struct KernelState {
    std::mutex mutex;
    std::map<int,std::unique_ptr<Thread>> threads;
    KernelState() {
        for(unsigned i=0;i<4;++i) {
            auto t=std::make_unique<Thread>();t->engine=std::make_unique<ObservedCPU>();
            t->engine->index=i;t->cpu=std::make_unique<CPUState>();t->cpu->cpu=t->engine.get();
            threads.emplace(i,std::move(t));
        }
    }
    void invalidate_jit_cache(Address start,size_t length);
};
'''
mid2=r'''
struct EmuEnvState {Memory mem;KernelState kernel;};
template<class T>struct Ptr {
    Address address;explicit Ptr(Address a):address(a){}
    T* get(Memory& mem)const{return reinterpret_cast<T*>(mem.bytes.data()+address-Memory::base);}
};
static bool valid_guest_range(EmuEnvState& e,uint64_t a,uint64_t n) {
    return emucap_vita::valid_ram_range(a,n,4096,[&](uint32_t begin,uint32_t end) {
        return begin>=Memory::base&&end>=begin&&uint64_t(end)-Memory::base<=e.mem.bytes.size();
    });
}
struct Region {
    std::string name;uint64_t size;bool writable,batch;
    std::function<bool(uint64_t,uint8_t*,size_t)> read;
    std::function<bool(uint64_t,const uint8_t*,size_t)> write;
};
struct BackendShell {virtual void set_buttons(uint64_t)=0;virtual ~BackendShell()=default;};
class VitaBackend:public BackendShell {
    EmuEnvState& emuenv_;std::string content_;std::vector<Region> regions_;
public:
'''
tail=r'''
    bool write(uint64_t a,const uint8_t* p,size_t n){return regions_[0].write(a,p,n);}
};
int main(int argc,char** argv) {
    if(argc!=2)return 2;
    const std::string mode=argv[1];
    EmuEnvState env;env.mem.bytes.fill(0x19);observed_memory=&env.mem;
    VitaBackend backend(env,"fixture.vpk");
    auto& owner=emucap_vita::scheduler();owner.ready(41,100);owner.enter(41);owner.enter(41);
    const auto before=env.mem.bytes;const uint64_t clock=owner.now_us();
    const std::array<uint8_t,8> payload={1,2,3,4,5,6,7,8};
    uint64_t address=Memory::base+16;size_t length=payload.size();
    bool input=mode.starts_with("input-");
    bool range=mode.starts_with("range-");
    if(mode=="range-null")address=0;
    if(mode=="range-wrap")address=UINT64_MAX-2;
    if(mode=="range-end")address=UINT32_MAX;
    if(mode=="range-oversize")length=SIZE_MAX;
    if(mode=="range-zero")length=0;
    if(mode=="replay")g_replaying=true;
    if(mode=="alloc-payload")allocation_budget=0;
    if(mode=="alloc-capacity")allocation_budget=1;
    if(mode=="input-alloc")allocation_budget=0;
    if(mode.starts_with("cache-before-")||mode.starts_with("cache-after-")) {
        fail_cpu=mode.back()-'0';fail_after=mode.starts_with("cache-after-");
    }
    if(mode=="noalloc-after-cache")deny_after_last=true;
    bool threw=false,accepted=false;
    try {
        if(input){backend.set_buttons(mode=="input-unchanged"?0:1);accepted=true;}
        else accepted=backend.write(address,payload.data(),length);
    }catch(...){threw=true;}
    allocation_budget=-1;
    bool fault=mode=="alloc-payload"||mode=="alloc-capacity"||mode=="input-alloc"||fail_cpu>=0;
    require(!owner.enabled()||owner.current()==41,"physical owner retained");
    require(owner.now_us()==clock&&g_frames==5,"prepare/write never advances clock or frame");
    require(guest_execution_calls==0,"cache invalidation never invokes Run or Step");
    if(fault) {
        require(threw,"injected failure is not silently accepted");
        require(env.mem.bytes==before,"failed write leaves every RAM byte unchanged");
        require(g_journal.empty(),"failed write leaves journal unchanged");
        require(g_emucap_ctrl_buttons.load()==0,"failed input leaves held state unchanged");
        if(fail_cpu<0)require(cpu_calls==0,"journal preparation fails before any Native cache effect");
        fail_cpu=-1;deny_after_last=false;
        bytes_changed_at_invalidation=false;journal_published_in_prepare=false;
        if(input) {
            backend.set_buttons(1);
            require(g_journal.size()==1&&g_emucap_ctrl_buttons.load()==0x4000,"input retry records exactly one event");
        } else {
            require(backend.write(Memory::base+16,payload.data(),payload.size()),"write retry succeeds");
            require(g_journal.size()==1,"write retry records exactly one event");
            require(std::equal(payload.begin(),payload.end(),env.mem.bytes.begin()+16),"write retry applies exact bytes");
            require(!bytes_changed_at_invalidation&&!journal_published_in_prepare,"retry prepares no RAM or journal before cache marks");
        }
    } else if(range) {
        require(!accepted&&!threw,"invalid range rejects before pointer access");
        require(env.mem.bytes==before&&g_journal.empty()&&cpu_calls==0,"invalid range has no RAM/journal/cache effects");
    } else if(input) {
        require(accepted&&!threw,"input succeeds without Native cache work");
        require(cpu_calls==0&&env.mem.bytes==before,"input does not touch RAM/cache");
        require(g_journal.size()==(mode=="input-unchanged"?0:1),"input event count exact");
    } else {
        require(accepted&&!threw,"valid write succeeds");
        require(std::equal(payload.begin(),payload.end(),env.mem.bytes.begin()+16),"valid write applies exact bytes");
        const bool recording=owner.enabled()&&mode!="replay"&&mode!="replay-disabled";
        require(g_journal.size()==(recording?1:0),"journal count exact for live/replay/disabled");
        require(!journal_published_in_prepare,"no event published while preparing cache");
        require(bytes_changed_at_invalidation==!owner.enabled(),"controlled cache precedes RAM; legacy Native order retained");
        if(recording&&g_journal.size()==1)require(g_journal[0].frame==5&&g_journal[0].address==address&&g_journal[0].data==std::vector<uint8_t>(payload.begin(),payload.end()),"committed event exact");
    }
    owner.leave(41);require(!owner.enabled()||owner.current()==41,"recursive owner preserved");owner.leave(41);
    std::printf("%s mode=%s checks=%u failures=%u cache_calls=%u\n",failures?"RED":"PASS",mode.c_str(),checks,failures,cpu_calls);
    return failures?1:0;
}
'''
modes=['alloc-payload','alloc-capacity',*[f'cache-before-{i}' for i in range(4)],
       *[f'cache-after-{i}' for i in range(4)],'success','noalloc-after-cache','legacy','replay',
       'replay-disabled','input-alloc','input-success','input-unchanged',
       'range-null','range-wrap','range-end','range-oversize','range-zero']
results=[]
with tempfile.TemporaryDirectory(prefix='vita-mutation-test-') as tmp:
    d=Path(tmp);cpp=d/'probe.cpp'
    cpp.write_text(preamble+jbody+hbody+mid1+cbody+kbody+dbody+enabled+button_table+mid2+constructor+buttons+tail)
    binary=d/'probe'
    subprocess.run(['c++','-std=c++23','-pthread','-Wall','-Wextra','-Werror',
                    '-I',str(root/'host'),'-I',str(up/'external/dynarmic/src'),
                    '-I',str(up/'external/dynarmic/externals/mcl/include'),
                    '-I',str(up/'external/boost'),str(cpp),'-o',str(binary)],check=True)
    for mode in modes:
        env=dict(os.environ,EMUCAP_VITA3K_DETERMINISTIC='0' if mode=='legacy' else '1',
                 EMUCAP_VITA3K_REPLAY_EXPERIMENTAL='0' if mode=='replay-disabled' else '1')
        p=subprocess.run([str(binary),mode],env=env,capture_output=True,text=True)
        print(p.stdout.strip(),flush=True)
        if p.stderr:print(p.stderr.strip(),flush=True)
        results.append({'mode':mode,'exit_code':p.returncode,'stdout':p.stdout,'stderr':p.stderr})
report={'passed':all(x['exit_code']==0 for x in results),'modes':len(results),'results':results,
        'source':str(args.source),'source_sha256':hashlib.sha256(args.source.read_bytes()).hexdigest(),
        'bindings':{name:hashlib.sha256(text.encode()).hexdigest() for name,text in
                    [('constructor',constructor),('set_buttons',buttons),('kernel_invalidate',kbody),
                     ('cpu_invalidate',cbody),('dynarmic_invalidate',dbody),('range_mark',jbody),
                     ('halt',hbody),('run',run),('step',step)]},
        'execution_order_source_check':'CacheInvalidation consumption precedes is_executing and RunCode/StepCode; range-mark+halt call no Run/Step',
        'scope':'Source/component only. Actual invalidation chain with real Boost/atomic; RAM/thread shells and failure points are fixtures. Partial cache invalidation is retained, not rolled back.'}
if args.report:args.report.write_text(json.dumps(report,indent=2))
if not report['passed']:raise SystemExit(1)
print('PASS Vita mutation preparation',len(modes),'modes')
