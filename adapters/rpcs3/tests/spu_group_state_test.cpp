// Included after the exact native syscall definition and its typed EOF reader.
#include "emucap_rpcs3_pause.h"
#include <array>
#include <cstdlib>
#include <iostream>

namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid() { return 1; } }
namespace fmt { [[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz) { std::abort(); } }
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx { u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool) { std::abort(); } }
namespace s=emucap_rpcs3::spu_group_state;
using Native=emucap_spu_group_state_native;
namespace {
unsigned checks=0;
void check(bool value,const char* message) { ++checks;if(!value){std::cerr<<"FAIL: "<<message<<'\n';std::abort();} }
uint64_t word(const s::Words& words,const std::string& key) {
    for(const auto& [name,value]:words)if(name==key)return value;
    std::cerr<<"missing word "<<key<<'\n';std::abort();
}
auto inventory() {
    std::vector<std::pair<std::string,const void*>> result;
    if(g_fxo->is_init())for(const auto& entry:*g_fxo)result.emplace_back(entry.first.name,entry.second);
    return result;
}
}
int main() {
    emucap_rpcs3::PauseCoordinator pause;
    auto gen=pause.request_pause();
    s::Frozen frozen=[&](uint64_t generation){return pause.is_quiescent(generation);};
    s::Words output;std::string error;
    check(pause.wait_until_quiescent(gen),"actual coordinator acknowledges frozen generation");
    check(!g_fxo->is_init(),"actual FXO initially uninitialized");
    check(s::capture(frozen,gen,output,error)&&error.empty(),"uninitialized FXO projects lifecycle without constructing");
    check(word(output,"spu_group_state.fxo_initialized")==0&&word(output,"spu_group_state.present")==0&&output.size()==3,"uninitialized phase has no fake scalar");
    check(!g_fxo->is_init(),"capture leaves native FXO uninitialized");
    const auto uninitialized=output;
    g_fxo->reset(); // Fixture setup only: native storage/order allocation, no object ctor.
    // Native FXO begin() assumes at least one initialized object; use an actual
    // native atomic as the unrelated fixture occupant for the absent phase.
    const auto* sentinel=g_fxo->init<atomic_t<u32>>(0xfeed1234u);
    check(sentinel&&sentinel->load()==0xfeed1234u,"unrelated actual native FXO occupant initialized before capture");
    check(g_fxo->is_init()&&!g_fxo->is_init<Native>(),"native FXO initialized with target absent");
    const auto absent_inventory=inventory();
    check(s::capture(frozen,gen,output,error),"initialized absent exact native type projects");
    check(word(output,"spu_group_state.fxo_initialized")==1&&word(output,"spu_group_state.present")==0&&output.size()==3,"initialized absent distinct from uninitialized");
    check(output!=uninitialized&&inventory()==absent_inventory&&!g_fxo->is_init<Native>(),"absent capture neither constructs nor changes FXO order/fields");
    const auto absent=output;
    const auto* object=g_fxo->init<Native>(); // Actual native constructor before capture.
    check(object&&object->state.load()==SYS_SPU_THREAD_GROUP_LOG_ON,"actual native local-type constructor sets ON");
    const auto ready_inventory=inventory();
    check(s::capture(frozen,gen,output,error),"initialized scalar captured through exact typed EOF reader");
    check(word(output,"spu_group_state.present")==1&&word(output,"spu_group_state.state")==0&&output.size()==4,"present ON zero distinguishable from absence");
    check(output!=absent&&inventory()==ready_inventory&&g_fxo->try_get<Native>()==object&&object->state.load()==0&&sentinel->load()==0xfeed1234u,"capture preserves object address/value and native FXO fields/order");
    const auto original=output;
    for(uint32_t bits: {1u,2u,0x80000000u,0xffffffffu}) {
        g_fxo->get<Native>().state.release(std::bit_cast<s32>(bits));
        check(s::capture(frozen,gen,output,error),"all atomic guest status bits observable");
        check(word(output,"spu_group_state.state")==bits&&output!=original,"GET_STATUS scalar perturbation changes projection without sign extension");
        check(std::bit_cast<u32>(object->state.load())==bits&&inventory()==ready_inventory,"capture never consumes/rewrites scalar or FXO metadata");
    }
    g_fxo->get<Native>().state.release(SYS_SPU_THREAD_GROUP_LOG_ON);
    check(s::capture(frozen,gen,output,error)&&output==original,"repeat/restored native state stable");
    check(!s::capture(frozen,0,output,error)&&output==original&&!error.empty(),"zero generation fails atomically");
    check(!s::capture(frozen,gen+1,output,error)&&output==original,"wrong actual generation fails atomically");
    check(!s::capture({},gen,output,error)&&output==original,"missing retained freeze fails atomically");
    check(pause.resume(gen),"native coordinator resumes actual generation");
    check(!s::capture(frozen,gen,output,error)&&output==original,"resumed generation cannot read state");
    gen=pause.request_pause();
    unsigned calls=0;
    s::Frozen revoked=[&](uint64_t generation){if(++calls==2)pause.resume(generation);return pause.is_quiescent(generation);};
    check(!s::capture(revoked,gen,output,error)&&output==original&&calls==2,"generation/lifetime revocation during read fails atomically");
    std::mutex mutex;std::condition_variable changed;bool running=false,finish=false;
    std::thread worker([&]{emucap_rpcs3::PauseCoordinator::Actor actor(pause);
        std::unique_lock lock(mutex);running=true;changed.notify_all();changed.wait(lock,[&]{return finish;});});
    {std::unique_lock lock(mutex);changed.wait(lock,[&]{return running;});}
    gen=pause.request_pause();
    check(!s::capture(frozen,gen,output,error)&&output==original,"registered active writer prevents capture despite pause request");
    {std::lock_guard lock(mutex);finish=true;}changed.notify_all();worker.join();
    check(s::capture(frozen,gen,output,error)&&output==original,"actual actor completion permits acknowledged capture");
    pause.cancel();check(!s::capture(frozen,gen,output,error)&&output==original,"cancelled freeze fails atomically");
    g_fxo->clear();
    check(!g_fxo->is_init(),"native fixture teardown releases actual FXO");
    std::cout<<"rpcs3-spu-group-state: "<<checks<<" checks PASS; exact local native type/FXO + real generation, no syscall execution\n";
}
