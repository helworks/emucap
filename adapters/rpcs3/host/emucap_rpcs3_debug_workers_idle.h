// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "Utilities/Thread.h"
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
struct cpu_prof;
class gdb_thread;
namespace emucap_rpcs3::debug_workers_idle {
enum class Family : std::uint32_t { profiler=0, gdb=1 };
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
using Frozen=std::function<bool(std::uint64_t)>;
struct Config {
    bool ppu_prof=false,spu_prof=false,spu_debug=false;
    std::string gdb_server;
    bool operator==(const Config&) const=default;
};
struct NativeState {std::uint32_t state=0;bool os_born=false,tasks=false,control_pending=false;};
struct Retained {bool idle=false;Words words;};
using Reader=bool(*)(Words&,std::string&);
// Explicit, immutable opt-in; the current private wrapper/profile is unchanged.
// Requires development-static-ppu AND DEBUG_WORKERS_IDLE=disabled-from-birth-v1.
bool selected();
Config current_config();
void born(Family,const void*);
void destroyed(Family,const void*);
bool enter(Family,const void*,bool actual_native_entry);
void profiler_producer(const void*);
void debug_attempt(); // throws explicit unsupported before native mutation
void register_reader(Family,Reader);
bool project(Family,bool fxo_initialized,const void*,NativeState,const Retained&,Words&,std::string&);
// Real coordinator generation + complete writer/RSX/config/FXO lifetime lease,
// retained throughout capture. No join, wake, task consumption or native save.
bool capture(const Frozen&,std::uint64_t,Words&,std::string&);
struct NativeAccess {
    template<class Context> static bool entry(Family family,Context& context){
        if(!selected())return false;
        const auto* base=thread_ctrl::get_current();
        if(!base||base->entry_point!=named_thread<Context>::trampoline)return enter(family,&context,false);
        const auto& named=*static_cast<const named_thread<Context>*>(base);
        return enter(family,&context,static_cast<const Context*>(&named)==&context && base->m_thread.load()!=0 && (base->m_sync.load()&3)==0);
    }
    template<class Context> static NativeState state(const named_thread<Context>& named){
        const auto& base=static_cast<const thread_base&>(named);
        const auto sync=base.m_sync.load();
        return {sync&3,base.m_thread.load()!=0,base.m_taskq.observe()!=nullptr,(sync&~3u)!=0};
    }
    static Retained profiler(const cpu_prof&);
    static Retained gdb(const gdb_thread&);
#ifdef EMUCAP_DEBUG_WORKERS_TEST
    // Portable test transport only; native start/entry/initialize/finalize and
    // all actual fields/task queues remain the pinned SDK implementation.
    static thread_base::native_entry test_bridge(u64(*)(thread_base*));
    template<unsigned> static void* test_entry(void*);
    static void test_gdb_retained(gdb_thread&,unsigned);
#endif
};
}
