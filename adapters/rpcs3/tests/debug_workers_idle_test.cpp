// SPDX-License-Identifier: GPL-2.0-or-later
// Included after exact pinned native context/lifecycle definitions, in Docker.
#include "emucap_rpcs3_pause.h"
#include "emucap_rpcs3.h"
#include <array>
#include <atomic>
#include <memory>
#include <csignal>
#include <execinfo.h>
namespace d=emucap_rpcs3::debug_workers_idle;

namespace {
__attribute__((constructor(101))) void crash_trace(){
    std::signal(SIGSEGV,+[](int){void* frames[40];const int count=backtrace(frames,40);backtrace_symbols_fd(frames,count,2);std::_Exit(90);});
}
unsigned checks=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool value,const char* message){++checks;if(!value){std::cerr<<"FAIL: "<<message<<'\n';std::abort();}}
uint64_t word(const d::Words& words,const std::string& key){for(const auto& [name,value]:words)if(name==key)return value;std::cerr<<"missing "<<key<<'\n';std::abort();}
d::Config config{false,false,false,"127.0.0.1:2345"};
std::mutex gate_mutex;std::condition_variable gate_changed;unsigned waiting=0;bool gate=false;
std::array<u64(*)(thread_base*),2> native_entries{};
unsigned native_entry_count=0;
gdb_thread* attempted_gdb=nullptr;
cpu_prof* attempted_prof=nullptr;
void before_error_exit(){
    if(attempted_gdb&&(!attempted_gdb->from_breakpoint||attempted_gdb->paused||attempted_gdb->pausedBy))std::_Exit(87);
    if(attempted_prof&&bool(attempted_prof->registered))std::_Exit(88);
    std::cerr<<"explicit unsupported BEFORE native mutation PASS\n";
}
}

emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}

// Link substitutes are limited to telemetry/log formatting/wait transport and
// config INPUT. No substitute writes native state/handle/taskq/worker fields.
namespace logs {
registerer::registerer(channel&){}
void message::broadcast(const char*,const fmt_type_info*,...)const{}
}
namespace utils {u64 _get_main_tid(){return 1;}u64 s_tsc_freq=1'000'000'000;}
namespace fmt {
[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}
[[noreturn]] void raw_throw_exception(std::source_location,const char*,const fmt_type_info*,const u64*){
    std::cerr<<"native explicit unsupported raised\n";before_error_exit();std::_Exit(86);
}
}
void fmt_class_string<const char*>::format(std::string&,u64){check(false,"unexpected diagnostic string formatting in fixture");}
s32 error_code::error_report(s32 result,const logs::message*,const char*,const fmt_type_info*,const u64*){return result;}
void atomic_wait_engine::notify_one(const void*){debug_test_native_touch();}
void atomic_wait_engine::notify_all(const void*){debug_test_native_touch();}
void atomic_wait_engine::set_wait_callback(bool(*)(const void*,u64,u64)){}
void atomic_wait_engine::wait(const void*,u32,u64,atomic_wait::info*){check(false,"unexpected native wait transport in bounded fixture");}
namespace stx {atomic_t<u32> g_launch_retainer{0};u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;

d::Config d::current_config(){
    if(thread_ctrl::get_current()){
        std::unique_lock lock(gate_mutex);
        if(gate){++waiting;gate_changed.notify_all();gate_changed.wait(lock,[]{return !gate;});}
    }
    return config;
}
// The test replaces only x64 asmjit transport with the SDK's portable dispatch
// shape. Actual pthread_create, native entry_point2, initialize, finished and
// task queue implementations above remain authoritative.
template<unsigned I> void* d::NativeAccess::test_entry(void* pointer){
    if(const auto next=thread_base::finalize(native_entries[I](static_cast<thread_base*>(pointer))))return next(thread_ctrl::get_current());
    return nullptr;
}
thread_base::native_entry d::NativeAccess::test_bridge(u64(*entry)(thread_base*)){
    check(native_entry_count<2,"exactly two native context trampolines");
    const unsigned i=native_entry_count++;native_entries[i]=entry;
    return i==0?&test_entry<0>:&test_entry<1>;
}
thread_base::native_entry thread_base::make_trampoline(u64(*entry)(thread_base*)){return d::NativeAccess::test_bridge(entry);}
void d::NativeAccess::test_gdb_retained(gdb_thread& source,unsigned field){
    source.server_socket=-1;source.client_socket=-1;source.selected_thread.reset();
    source.continue_ops_thread_id=0;source.general_ops_thread_id=0;source.from_breakpoint=true;source.paused=false;source.pausedBy=0;
    switch(field){case 1:source.server_socket=-2;break;case 2:source.client_socket=-2;break;
    case 3:source.continue_ops_thread_id=0x8000000000000001ull;break;case 4:source.general_ops_thread_id=0xffffffffffffffffull;break;
    case 5:source.from_breakpoint=false;break;case 6:source.paused=true;break;case 7:source.pausedBy=0x8000000000000000ull;break;default:break;}
}

int main(int argc,char** argv){
    const std::string mode=argc>1?argv[1]:"normal";
    emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;auto generation=pause.request_pause();
    bool writer_lease=true,rsx_ack=true;
    d::Frozen frozen=[&](uint64_t gen){return writer_lease&&rsx_ack&&pause.is_quiescent(gen);};
    auto observe=[&](const d::Frozen& lease,uint64_t gen,d::Words& output,std::string& error){
        debug_test_capture_phase=true;const bool result=d::capture(lease,gen,output,error);debug_test_capture_phase=false;return result;
    };
    d::Words output={{"sentinel",0x1234}};std::string error;
    if(mode=="unknown"){
        check(!d::selected(),"unknown/default opt-in is false");
        const auto before=output;check(!observe(frozen,generation,output,error)&&output==before&&!error.empty(),"unknown profile fails atomic");
        std::cout<<"unknown profile "<<checks<<" checks PASS\n";return 0;
    }
    check(d::selected(),"explicit immutable test-only opt-in selected");
    check(pause.wait_until_quiescent(generation),"actual coordinator generation frozen");
    check(!g_fxo->is_init(),"native FXO uninitialized");
    check(observe(frozen,generation,output,error),"uninitialized lifecycle capture");
    check(!word(output,"debug.profiler.fxo_initialized")&&!word(output,"debug.gdb.present"),"uninitialized phase typed");
    const auto uninitialized=output;
    g_fxo->reset();g_fxo->init<atomic_t<u32>>(0x1234);
    check(observe(frozen,generation,output,error)&&output!=uninitialized,"initialized absent phase distinct");
    check(word(output,"debug.profiler.fxo_initialized")==1&&!word(output,"debug.profiler.present"),"actual FXO target absence");
    if(mode.starts_with("birth-")){
        config.ppu_prof=mode=="birth-ppu";config.spu_prof=mode=="birth-spu";config.spu_debug=mode=="birth-debug";
        cpu_profiler bad_birth{stx::launch_retainer{}};
        config.ppu_prof=config.spu_prof=config.spu_debug=false;
        attempted_prof=&bad_birth;
        bad_birth=thread_state::created;
        while(static_cast<thread_state>(bad_birth)!=thread_state::finished)std::this_thread::yield();
        check(false,"ON-at-birth must reject actual native entry before legacy work");
    }
    {
        cpu_profiler standby{stx::launch_retainer{}};
        const auto native=d::NativeAccess::state(standby);
        check(native.state==3&&!native.os_born,"actual native standby finished without OS birth");
        const auto before=output;
        check(!d::project(d::Family::profiler,true,static_cast<const cpu_prof*>(&standby),native,d::NativeAccess::profiler(standby),output,error)&&output==before,"standby cannot attest actual entry");
        // SDK standby lifetime requires eventual launch before its destructor's
        // actual pthread_join. This is fixture setup/teardown, never capture.
        standby=thread_state::created;
        while(static_cast<thread_state>(standby)!=thread_state::finished)std::this_thread::yield();
        check(d::NativeAccess::state(standby).os_born,"rejected standby later genuinely starts/finishes before teardown");
    }
    {std::lock_guard lock(gate_mutex);gate=true;}
    auto* profiler_worker=g_fxo->init<cpu_profiler>();
    auto* gdb_worker=g_fxo->init<gdb_server>();
    {std::unique_lock lock(gate_mutex);gate_changed.wait(lock,[]{return waiting==2;});}
    check(d::NativeAccess::state(*profiler_worker).os_born&&d::NativeAccess::state(*gdb_worker).os_born,"actual pthread_create + native initialize observed");
    const auto absent=output;
    check(!observe(frozen,generation,output,error)&&output==absent,"actual native unfinished entry rejects");
    {std::lock_guard lock(gate_mutex);gate=false;}gate_changed.notify_all();
    // No host deadline: wait for the actual native completion publication.
    while(static_cast<thread_state>(*profiler_worker)!=thread_state::finished||static_cast<thread_state>(*gdb_worker)!=thread_state::finished)std::this_thread::yield();
    check(observe(frozen,generation,output,error),"actual born/entered/finished workers + empty native queues capture");
    check(word(output,"debug.profiler.actual_entry")==1&&word(output,"debug.gdb.finished")==1,"both exact native workers certified");
    check(word(output,"debug_workers.current.gdb_server.length")==config.gdb_server.size()&&word(output,"debug.gdb.birth.gdb_server.byte.13")=='5',"all current/birth endpoint bytes including last");
    const auto baseline=output;
    const auto prof_native=d::NativeAccess::state(*profiler_worker),gdb_native=d::NativeAccess::state(*gdb_worker);
    const auto prof_fields=d::NativeAccess::profiler(*profiler_worker).words,gdb_fields=d::NativeAccess::gdb(*gdb_worker).words;
    for(unsigned i=0;i<3;++i)check(observe(frozen,generation,output,error)&&output==baseline,"repeated pure observation stable");
    check(d::NativeAccess::profiler(*profiler_worker).words==prof_fields&&d::NativeAccess::gdb(*gdb_worker).words==gdb_fields&&
        d::NativeAccess::state(*profiler_worker).state==prof_native.state&&d::NativeAccess::state(*gdb_worker).tasks==gdb_native.tasks,"capture preserves actual native fields/states/queues");
    if(mode=="debug-attempt"){
        attempted_gdb=gdb_worker;gdb_worker->pause_from(nullptr);return 89;
    }
    if(mode=="profile-attempt"){
        attempted_prof=profiler_worker;
        d::profiler_producer(static_cast<const cpu_prof*>(profiler_worker));profiler_worker->registered.push(0);return 89;
    }
    auto reject=[&](const char* why){check(!observe(frozen,generation,output,error)&&output==baseline&&!error.empty(),why);};
    for(unsigned i=0;i<3;++i){
        if(i==0)config.ppu_prof=true;else if(i==1)config.spu_prof=true;else config.spu_debug=true;
        reject("each actual current profiling input must remain OFF");config.ppu_prof=config.spu_prof=config.spu_debug=false;
    }
    config.gdb_server.back()='6';reject("last endpoint byte drift from birth fails");config.gdb_server.back()='5';
    config.gdb_server.append(4096,'x');reject("oversized endpoint unmodeled fails");config.gdb_server="127.0.0.1:2345";
    for(auto* stats:{&profiler_worker->all_ppu_threads_info,&profiler_worker->all_spu_threads_info}){
        for(auto* scalar:{&stats->samples,&stats->idle,&stats->reservation_samples,&stats->new_samples}){
            *scalar=0x8000000000000000ull;reject("every native retained statistics scalar rejected");*scalar=0;
        }
        stats->freq.emplace(0xffffffffffffffffull,1);reject("native retained histogram rejected");stats->freq.clear();
    }
    for(unsigned i=1;i<=7;++i){d::NativeAccess::test_gdb_retained(*gdb_worker,i);reject("native GDB socket/ID/last-bit/paused state rejected");d::NativeAccess::test_gdb_retained(*gdb_worker,0);}
    check(observe(frozen,generation,output,error)&&output==baseline,"restored exact native fields recover same witness");
    writer_lease=false;reject("missing full writer/lifetime lease fails");writer_lease=true;
    rsx_ack=false;reject("missing actual RSX acknowledgment fails");rsx_ack=true;
    check(!observe(frozen,0,output,error)&&output==baseline,"zero generation rejects atomically");
    check(!observe(frozen,generation+1,output,error)&&output==baseline,"wrong actual generation rejects atomically");
    check(!observe({},generation,output,error)&&output==baseline,"absent freeze predicate rejects");
    unsigned calls=0;d::Frozen revoke=[&](uint64_t gen){if(++calls==3)pause.resume(gen);return frozen(gen);};
    check(!observe(revoke,generation,output,error)&&output==baseline&&calls==3,"revocation before second exact reader fails atomic");
    generation=pause.request_pause();calls=0;d::Frozen final_revoke=[&](uint64_t gen){if(++calls==4)pause.resume(gen);return frozen(gen);};
    check(!observe(final_revoke,generation,output,error)&&output==baseline&&calls==4,"final generation verification catches revocation");
    generation=pause.request_pause();
    calls=0;d::Frozen final_revoke_true=[&](uint64_t gen){if(++calls==4)pause.resume(gen);return true;};
    check(!observe(final_revoke_true,generation,output,error)&&output==baseline&&calls==4&&!error.empty(),"last callback revokes actual generation but returns true: no publication");
    generation=pause.request_pause();
    for(unsigned point=1;point<=4;++point)for(unsigned mutation=0;mutation<3;++mutation){
        emucap_rpcs3::PauseCoordinator local,replacement;coordinator=&local;
        const auto gen=local.request_pause();replacement.request_pause();unsigned invocations=0;
        d::Frozen changed_true=[&](uint64_t current){
            if(++invocations==point){if(mutation==0)local.resume(current);else if(mutation==1)coordinator=&replacement;else coordinator=nullptr;}
            return true;
        };
        check(!observe(changed_true,gen,output,error)&&output==baseline&&invocations==point&&!error.empty(),"every callback rechecks actual coordinator identity/quiescence despite true");
        coordinator=&pause;
    }
    unsigned invocations=0;d::Frozen claimed=[&](uint64_t){++invocations;return true;};
    coordinator=nullptr;
    check(!observe(claimed,generation,output,error)&&output==baseline&&!invocations&&!error.empty(),"missing actual coordinator rejects before claimed freeze");
    coordinator=&pause;
    check(!observe(claimed,generation+1,output,error)&&output==baseline&&!invocations,"claimed true cannot replace actual coordinator generation");
    pause.resume(generation);
    check(!observe(claimed,generation,output,error)&&output==baseline&&!invocations,"claimed true cannot replace actual quiescence");
    generation=pause.request_pause();
    auto closure_ref=std::make_shared<int>(7);std::weak_ptr<int> weak=closure_ref;unsigned executed=0;
    (*profiler_worker)([&,held=closure_ref]{++executed;});closure_ref.reset();
    check(d::NativeAccess::state(*profiler_worker).tasks&&!weak.expired(),"actual SDK task queue retains actual closure");
    reject("actual native taskq prevents capture; no drain/execute");
    check(d::NativeAccess::state(*profiler_worker).tasks&&executed==0&&!weak.expired(),"failed capture preserves closure/taskq/ref lifetime");
    profiler_worker->registered.push(0x1234);reject("registered CPU ID retained is unsupported");
    check(bool(profiler_worker->registered),"registered queue not consumed by capture");
    pause.cancel();reject("cancelled coordinator cannot capture");
    g_fxo->clear(); // Actual native teardown discards queued task, after capture.
    check(!g_fxo->is_init()&&executed==0&&weak.expired(),"native fixture teardown discards closure only outside capture");
    std::cout<<"rpcs3-debug-workers-idle: "<<checks<<" checks PASS; actual SDK pthread/entry/finished/taskq + typed FXO\n";
}
