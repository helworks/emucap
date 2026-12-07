// First native integration layer. Logical HLE waits/time sources are added by
// the development hook pass before this can be enabled in a real guest session.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_spu_execution.h"
#include "native_spu_vertical.h"
#include "native_spu_opcode.h"
#include "native_spu_opcode_state.h"
#include "native_spu_dma_state.h"
#include "native_fxo_lifetime.h"
#include "native_profile.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/SPUOpcodes.h"
#include "Emu/Cell/SPUAnalyser.h"
const extern spu_decoder<spu_itype> g_spu_itype;
#include "Emu/Cell/lv2/sys_spu.h"
#include <shared_mutex>
#include <exception>
#include <thread>
#include "native_cpu_source.h"
#ifdef EMUCAP_RPCS3_NATIVE_VFS_V1
#include "native_vfs.h"
#endif
#include "native_scheduler.h"
#include "native_boundary.h"
#include "native_mcp_input.h"
#include "native_replay.h"
#include "native_lv2.h"
#include "native_timers.h"
#include "native_vblank.h"
#include "native_hle_commands.h"
#include "native_rsx_turn.h"
#include "scheduler.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef EMUCAP_RPCS3_DIAGNOSTIC_TRACE
#include <fstream>
#include <mutex>
#include "Emu/RSX/RSXThread.h"
#endif

namespace emucap_rpcs3::native_scheduler {
namespace {
DeterministicScheduler schedule(128);
#ifdef EMUCAP_RPCS3_DIAGNOSTIC_TRACE
std::mutex trace_mutex;
void trace(const char* point,const ppu_thread* ppu=nullptr,uint64_t actor=0) {
  const char* path=std::getenv("EMUCAP_RPCS3_NATIVE_TRACE");if(!path||!*path)return;
  std::lock_guard lock(trace_mutex);
  std::ofstream out(path,std::ios::app);if(!out)return;
  const auto words=schedule.semantic_words();
  const auto flags=ppu?static_cast<u32>(+ppu->state):0;
  const auto id=ppu?ppu->id:actor;
  out<<"{\"point\":\""<<point<<"\",\"ppu\":"<<id<<",\"flags\":"<<flags
     <<",\"cia\":"<<(ppu?ppu->cia:0)<<",\"stopped\":"<<(ppu&&ppu->is_stopped())
     <<",\"joiner\":"<<(ppu?static_cast<u32>(ppu->joiner.load()):0)<<",\"guest_r3\":"<<(ppu?ppu->gpr[3]:0)
     <<",\"requires_handoff\":"<<schedule.requires_handoff(id)<<",\"core\":{";
  bool first=true;for(const auto& word:words){if(!first)out<<',';first=false;out<<'"'<<word.first<<"\":"<<word.second;}
  out<<"},\"pause\":{";first=true;
  if(const auto* pause=emucap_rpcs3_pause_coordinator())for(const auto& word:pause->diagnostic_words()){
    if(!first)out<<',';first=false;out<<'"'<<word.first<<"\":"<<word.second;
  }
  out<<"},\"rsx_ack\":";
  if(const auto* rsx=::rsx::get_current_renderer())out<<unsigned(!!rsx->external_interrupt_ack);else out<<0;
  out<<"}\n";
}
#else
void trace(const char*,const ppu_thread* =nullptr,uint64_t=0) {}
#endif
// Only fixtures with the complete development wait/time hook set may opt in.
// The active wrapper never sets this flag.
bool requested() {
  static const bool value = [] {
    const char* text = std::getenv("EMUCAP_RPCS3_NATIVE_SCHEDULER");
    return text && std::strcmp(text, "development-static-ppu") == 0;
  }();
  return value;
}
template<class NativeCpu> bool reacquire(NativeCpu& ppu) {
  // Restores the upstream CPU counter and handles native suspend/memory flags
  // before returning to command consumption or the next PPC instruction.
  return !ppu.check_state();
}
template<class NativeCpu> bool synchronize_timers(NativeCpu& source) {
  std::vector<native_timers::Deadline> timers;
  std::string error;
  if (!native_timers::collect(timers, error)) {
    std::fprintf(stderr, "[emucap-native-timer] %s\n", error.c_str()); schedule.cancel(); return false;
  }
  for (const auto& programmed : schedule.device_events(1)) {
    const auto found = std::find_if(timers.begin(), timers.end(), [&](const auto& timer) { return timer.id == programmed.id; });
    if (found == timers.end() && !schedule.cancel_device_event(source.id, 1, programmed.id)) return false;
  }
  for (const auto& timer : timers)
    if (!schedule.set_device_event(source.id, {1, timer.id, timer.ticks})) return false;
  return true;
}
template<class NativeCpu> bool synchronize_vblank(NativeCpu& source) {
  std::optional<uint64_t> deadline;std::string error;
  if(!native_vblank::synchronize(source,schedule.now(),deadline,error)) {
    std::fprintf(stderr,"[emucap-native-vblank] %s\n",error.c_str());schedule.cancel();return false;
  }
  if(deadline)return schedule.set_device_event(source.id,{2,1,*deadline});
  return schedule.cancel_device_event(source.id,2,1);
}
template<class NativeCpu> bool deliver_deadlines(NativeCpu& source, bool blocked=false) {
  for (;;) {
    std::vector<uint64_t> due;
    if (!schedule.drain_deadlines(source.id, due)) return false;
    // Native wakeups run outside core/native locks under the old transaction.
    for (auto id : due) {
      const auto target = idm::get<named_thread<ppu_thread>>(static_cast<u32>(id), [](ppu_thread&) {});
      if (!target) { schedule.cancel(); return false; }
      lv2_obj::awake(target.get());
    }
    std::vector<DeterministicScheduler::DeviceEvent> events;
    if (!schedule.drain_device_events(source.id, events)) return false;
    if (events.empty()) return true;
    for (const auto& event : events) {
      std::string error;
      bool ok=false;
      if(event.domain==1&&event.id<=UINT32_MAX)
        ok=native_timers::deliver(static_cast<uint32_t>(event.id),schedule.now()/80,error);
      else if(event.domain==2&&event.id==1) {
        ok=schedule.delegate_device_event(source.id,event)&&native_vblank::deliver(source,event.deadline,
          [&]{return schedule.enter_device_delegate(source.id,event);},
          [&]{return schedule.leave_device_delegate(source.id,event);},error);
      }
      else if(event.domain==3) {
        ok=schedule.delegate_device_event(source.id,event)&&native_rsx_turn::deliver(source,event.id,event.deadline,
          [&]{return schedule.enter_device_delegate(source.id,event);},
          [&]{return schedule.leave_device_delegate(source.id,event);},error);
      }
#ifdef EMUCAP_RPCS3_NATIVE_VFS_V1
      else if(event.domain==4)ok=native_vfs::deliver(source,event.id,event.deadline,error);
#endif
      if(!ok){
        std::fprintf(stderr,"[emucap-native-device] delivery rejected: %s\n",error.c_str());
        // A rejected pre-post transaction is terminal for this private profile.
        // Fail pending controller/replay tickets, retaining the undelivered Core
        // event and source ownership. Do not return a fictitious HLE wake result:
        // unwind only after upstream teardown supplies actual Native exit flags.
        native_boundary::cancel();native_replay::cancel();
        SafeWait rejected_wait;
        while(!source.is_stopped()&&thread_ctrl::state()!=thread_state::aborting) {
          const auto state=+source.state;
          if(::is_stopped(state))break;
          source.state.wait(state);
        }
        rejected_wait.finish();return false;
      }
      if (!schedule.complete_device_event(source.id, event)) return false;
      if(event.domain==2) {
        if(!native_vblank::advance(event.deadline,error)||!synchronize_vblank(source)){schedule.cancel();return false;}
        if(!blocked&&!schedule.requires_handoff(source.id)&&!reacquire(source))return false;
      }
      if(event.domain==3&&!blocked&&!schedule.requires_handoff(source.id)&&!source.is_stopped()&&!reacquire(source))return false;
    }
    // Native periodic transitions may still be due at this same logical tick.
    if (!synchronize_timers(source)) return false;
  }
}
bool settle_wait(ppu_thread& source) {
  for (;;) {
    if (!deliver_deadlines(source, true)) return false;
    native_lv2::publish_local(source);
    if (!native_replay::checkpoint_wait(source) || !native_boundary::poll_wait(source)) return false;
    if (!ThreadActor::checkpoint()) return false;
    const auto before = schedule.now();
    bool ready = false;
    if (!schedule.advance_device_wait(source.id, ready)) return false;
    // A newly advanced deadline is delivered before committing the wait, even
    // when a CPU timeout and a device expiration share the same logical tick.
    if (schedule.now() == before) return true;
  }
}
bool fixture_phase_stop(ppu_thread& ppu) {
  if (!native_hle_commands::idle()) return true;
  struct Stops {
    uint32_t address = 0;
    std::vector<uint32_t> phases;
    size_t next = 0;
    Stops() {
      const char* address_text = std::getenv("EMUCAP_RPCS3_NATIVE_PHASE_ADDRESS");
      if (!address_text) return;
      char* end = nullptr;
      const auto parsed = std::strtoull(address_text, &end, 0);
      ensure(end && !*end && parsed <= UINT32_MAX - 3);
      address = static_cast<uint32_t>(parsed);
      const char* text = std::getenv("EMUCAP_RPCS3_NATIVE_PHASE_STOPS");
      while (text && *text) {
        const auto phase = std::strtoull(text, &end, 0);
        ensure(end != text && phase <= UINT32_MAX && (!*end || *end == ','));
        phases.push_back(static_cast<uint32_t>(phase));
        text = *end ? end + 1 : end;
      }
    }
  };
  static Stops stops;
  if (!stops.address || stops.next == stops.phases.size() || !vm::check_addr(stops.address, vm::page_readable, 4)) return true;
  const auto* bytes = vm::g_base_addr + stops.address;
  const uint32_t phase = uint32_t(bytes[0]) << 24 | uint32_t(bytes[1]) << 16 | uint32_t(bytes[2]) << 8 | bytes[3];
  if (phase != stops.phases[stops.next]) return true;
  ++stops.next;
  const auto position = schedule.position();
  std::fprintf(stderr, "[emucap-native-scheduler] fixture phase=%u tick=%llu actor=%llu sequence=%llu\n", phase,
               static_cast<unsigned long long>(position.tick), static_cast<unsigned long long>(position.actor),
               static_cast<unsigned long long>(position.sequence));
  // Diagnostic fixture stop is decided by guest data at an instruction boundary,
  // never by elapsed host time. Keep ownership until native debug park completes.
  if(native_mcp_input::requested()) {
    std::string error;
    const bool retained=native_boundary::visit(ppu,[](auto& boundary,std::string& why) {
      mcp::Target target;
      {
        mcp::Gate::Writer writer;
        if(!mcp::gate().enter(boundary,writer,why))return false;
        target=writer.target(); // Actual selected Producer session, no input effect.
      } // No MCP borrow spans retain/handoff/ACK waits.
      return native_boundary::retain_stop_and_drain(boundary,target,why);
    },error);
    if(!retained){
      std::fprintf(stderr,"[emucap-native-scheduler] retained fixture stop rejected: %s\n",error.c_str());
      native_boundary::cancel();
    }
    return retained;
  }
  lv2_obj::prepare_for_sleep(ppu);
  Emu.Pause(false, false);
  return !ppu.check_state();
}
}
bool enabled() { return requested(); }
bool reserve(uint32_t id, int priority) {
  if (!enabled()) return true;
  if (!schedule.reserve(id, priority, false)) return false;
  native_lv2::reserve(id);
  return true;
}
bool command_ready(uint32_t id) {
  if(!enabled())return true;
  const bool ok=schedule.make_runnable(id);trace("command.ready",nullptr,id);return ok;
}
bool start() { return !enabled() || schedule.start(); }
bool publish_run_queue(const std::vector<uint32_t>& ids) {
  if (!enabled()) return true;
  const bool ok=schedule.native_run_queue(std::vector<uint64_t>(ids.begin(), ids.end()));
  trace("native.queue");return ok;
}
bool admit(ppu_thread& ppu) {
  if (!enabled()) return true;
  native_lv2::publish_local(ppu);
  if (schedule.is_owner(ppu.id)) return true;
  // A parked CPU must not hold an upstream CPU-counter slot: suspend_all or
  // reservation operations on another actor would otherwise wait for this CPU.
  lv2_obj::prepare_for_sleep(ppu);
  SafeWait wait;
  if (!wait || !schedule.enter(ppu.id)) return false;
  if (!wait.finish()) return false;
  // Startup commands initialize the native scheduler while suspend is still
  // set. The original exec_task/test_stopped path restores the CPU counter
  // before PPC execution; checking state here would block initialize itself.
  return true;
}
bool instruction(ppu_thread& ppu) {
  if (!enabled()) return true;
  native_spu_vertical::require_healthy();
  // Actual GPU startup and published FIFO work precede HLE's renderer/VBlank
  // waits. Otherwise that startup would wait for a turn this source never gave.
  std::optional<uint64_t> rsx_epoch;std::string rsx_error;
  if(!native_rsx_turn::prepare(ppu,rsx_epoch,rsx_error)) {
    std::fprintf(stderr,"[emucap-rsx-turn] %s\n",rsx_error.c_str());schedule.cancel();return false;
  }
  if(rsx_epoch&&(!schedule.set_device_event(ppu.id,{3,*rsx_epoch,schedule.now()})||!deliver_deadlines(ppu)))return false;
  std::string hle_error;
  if (!native_hle_commands::synchronize(ppu,hle_error)) {
    std::fprintf(stderr,"[emucap-native-hle] %s\n",hle_error.c_str());schedule.cancel();return false;
  }
  if (!synchronize_vblank(ppu) || !synchronize_timers(ppu) || !deliver_deadlines(ppu)) return false;
  // PPUThread invokes this hook AFTER the native decoder executed one opcode.
  // Its charge is unconditional even when that opcode exited or preempted us.
  const auto charged = schedule.charge(ppu.id);
  if (charged == DeterministicScheduler::Tick::cancelled || !deliver_deadlines(ppu)) return false;
  native_lv2::publish_local(ppu);
  if (!native_replay::checkpoint(ppu)) return false;
  if (!native_boundary::poll(ppu)) return false;
  if (!fixture_phase_stop(ppu)) return false;
  const bool preempted=schedule.requires_handoff(ppu.id);
  if(preempted||ppu.is_stopped())trace("instruction.stop_or_preempt",&ppu);
  // Native stop/exit/again/req_exit must unwind its own terminal/retry path.
  // A removed terminal PPU still owns this lease until actual CPU cleanup calls
  // retire(); awaiting a PPE slot here would prevent the join it must complete.
  if (ppu.is_stopped()) return true;
  switch (charged) {
  case DeterministicScheduler::Tick::cancelled: return false;
  case DeterministicScheduler::Tick::running: if(!preempted)return true; break;
  case DeterministicScheduler::Tick::handoff: break;
  }
  // Rotate the actual priority/FIFO list before selecting another actor. This
  // advances the native two-PPE window rather than increasing the PPU limit.
  if(!preempted)lv2_obj::yield(ppu);
  lv2_obj::prepare_for_sleep(ppu);
  native_lv2::publish_local(ppu);
  trace("handoff.before",&ppu);
  if (!schedule.begin_handoff(ppu.id)) return false;
  trace("handoff.await",&ppu);
  SafeWait wait;
  if (!wait || !schedule.await(ppu.id)) return false;
  if (!wait.finish()) return false;
  trace("handoff.resumed",&ppu);
  return reacquire(ppu);
}
bool wait_timeout(ppu_thread& ppu, uint64_t usec) {
  const uint64_t start = schedule.now();
  uint64_t deadline;
  if (ppu.end_time != umax) {
    if (ppu.end_time > DeterministicScheduler::forever / 80) { schedule.cancel(); return false; }
    deadline = ppu.end_time * 80;
  } else {
    if (usec > (DeterministicScheduler::forever - start) / 80) { schedule.cancel(); return false; }
    deadline = start + usec * 80;
  }
  lv2_obj::prepare_for_sleep(ppu);
  trace("deadline_wait.prepare",&ppu);
  if (!schedule.prepare_wait(ppu.id, deadline) || !settle_wait(ppu)) return false;
  native_lv2::publish_local(ppu);
  if (!schedule.commit_wait(ppu.id)) return false;
  SafeWait wait;
  if (!wait || !schedule.await(ppu.id) || !wait.finish()) return false;
  const bool expired = schedule.wake_reason(ppu.id) == DeterministicScheduler::Wake::deadline;
  return expired;
}
bool begin_event_wait(ppu_thread& ppu) {
  if (!enabled()) return true;
  lv2_obj::prepare_for_sleep(ppu);
  if (!schedule.prepare_wait(ppu.id) || !settle_wait(ppu)) return false;
  native_lv2::publish_local(ppu);
  trace("native_wait.commit",&ppu);
  return schedule.commit_wait(ppu.id);
}
bool prepare_command_wait(ppu_thread& ppu) {
  if (!enabled()) return true;
  lv2_obj::prepare_for_sleep(ppu);
  return schedule.prepare_wait(ppu.id);
}
bool commit_command_wait(ppu_thread& ppu) {
  if (!enabled()) return true;
  if (!settle_wait(ppu)) return false;
  native_lv2::publish_local(ppu);
  trace("command_wait.commit",&ppu);
  return schedule.commit_wait(ppu.id);
}
bool begin_join_wait(ppu_thread& ppu, uint32_t target) {
  if (!enabled()) return true;
  lv2_obj::prepare_for_sleep(ppu);
  trace("join_wait.prepare",&ppu);
  if (!schedule.prepare_join(ppu.id, target) || !settle_wait(ppu)) return false;
  native_lv2::publish_local(ppu);
  trace("native_wait.commit",&ppu);
  return schedule.commit_wait(ppu.id);
}
bool begin_zombie_wait(ppu_thread& ppu) {
  if (!enabled()) return true;
  if (!schedule.cleanup_actor(ppu.id)) return false;
  return begin_event_wait(ppu);
}
bool await_native_wait(uint32_t id) {
  if(!enabled())return true;
  trace("native_wait.await",nullptr,id);const bool ok=schedule.await(id);trace("native_wait.resumed",nullptr,id);return ok;
}
uint64_t timebase() { return schedule.now(); }
uint64_t guest_us() { return schedule.now() / 80; }
void retire(uint32_t id) { if (enabled()) { trace("actor.retire.before",nullptr,id); native_lv2::retire(id); schedule.finish(id); trace("actor.retire.after",nullptr,id); } }
void cancel() { if (enabled()) { native_rsx_turn::cancel();native_vblank::cancel(); native_replay::cancel(); native_boundary::cancel(); schedule.cancel(); } }
bool physical_owner(uint64_t source) {return enabled()&&schedule.is_owner(source);}
#ifdef EMUCAP_RPCS3_NATIVE_VFS_V1
bool vfs_turn(ppu_thread& source,uint64_t request,std::string& error) {
 if(!enabled()||!native_vfs::requested()||!request||!physical_owner(source.id)) {
  error="VFS request requires actual PPU Core owner";return false;
 }
 if(!synchronize_vblank(source)||!synchronize_timers(source)||
    !schedule.set_device_event(source.id,{4,request,schedule.now()})||
    !deliver_deadlines(source,true)||!physical_owner(source.id)) {
  if(error.empty())error="VFS causal device transaction failed";return false;
 }
 error.clear();return true;
}
#endif
bool can_reacquire(ppu_thread& source) {return !source.is_stopped()&&!(source.state & cpu_flag::ret)&&!schedule.requires_handoff(source.id);}
bool can_reacquire(cpu_thread& source) {
 std::string error;return native_cpu_source::valid(source,error)&&!source.is_stopped()&&!(source.state&cpu_flag::ret)&&!schedule.requires_handoff(source.id);
}
bool service_cpu_events(cpu_thread& source,std::string& error) {
 if(!enabled()){error="Native generic event service requires its enabled causal scheduler";return false;}
 if(!native_cpu_source::valid(source,error))return false;
 std::optional<uint64_t> epoch;
 if(!native_rsx_turn::prepare(source,epoch,error))return false;
 if(epoch&&(!schedule.set_device_event(source.id,{3,*epoch,schedule.now()})||!deliver_deadlines(source)))return false;
 if(!native_hle_commands::synchronize(source,error))return false;
 if(!synchronize_vblank(source)||!synchronize_timers(source)||!deliver_deadlines(source)) {
  if(error.empty())error="Native generic CPU event transaction failed";return false;
 }
 error.clear();return true;
}
bool read_actual_delegate(CoreTurn& output) {
  const auto actual=schedule.actual_device_delegate();
  if(!actual)return false;
  output={actual->source,actual->event.domain,actual->event.id,actual->event.deadline,actual->tick,actual->sequence};
  return true;
}
Checkpoint checkpoint() {
  native_spu_vertical::require_healthy();
  const auto position = schedule.position();
  return {position.tick, position.actor, position.sequence};
}
std::vector<std::pair<std::string, uint64_t>> semantic_words() {
  native_spu_vertical::require_healthy();
  auto words = schedule.semantic_words();
  const auto vblank=native_vblank::semantic_words();words.insert(words.end(),vblank.begin(),vblank.end());
  if(native_rsx_turn::enabled()) {
    const auto rsx=native_rsx_turn::semantic_words();words.insert(words.end(),rsx.begin(),rsx.end());
  }
  for(const auto& word:native_spu_vertical::semantic_words())words.push_back(word);
  words.emplace_back("clock.ticks_per_us", 80);
  words.emplace_back("clock.epoch_seconds", 1704067200);
  return words;
}
}

namespace emucap_rpcs3::native_spu_execution {
namespace {
bool reject(const char* why) {
 std::fprintf(stderr,"[emucap-native-spu] %s\n",why);return false;
}
bool actual_spu(spu_thread& source) {
 return source.get_class()==thread_class::spu;
}
}
bool reserve(spu_thread& source) {
 if(!native_spu_vertical::enabled())return true;
 if(!actual_spu(source))return reject("SPU registration requires actual Native SPU class");
 return native_scheduler::schedule.reserve(source.id,0,false,DeterministicScheduler::ActorClass::spu);
}
bool ready(cpu_thread& creator,spu_thread& target) {
 if(!native_spu_vertical::enabled())return true;
 std::string error;
 if(!native_cpu_source::valid(creator,error))return reject(error.c_str());
 // These fields are read inside the actual start caller's group lifetime/lock.
 if(!actual_spu(target)||target.is_stopped()||!(target.status_npc.load().status&SPU_STATUS_RUNNING))
  return reject("SPU readiness precedes actual Native running publication");
 return native_scheduler::schedule.ready_spu(target.id);
}
bool admit(spu_thread& source) {
 if(!native_spu_vertical::enabled())return true;
 if(!actual_spu(source))return reject("SPU admission requires actual Native SPU class");
 auto& core=native_scheduler::schedule;
 if(core.is_owner(source.id))return true;
 // Drop actual Native CPU-counter/VM participation before awaiting the Core.
 lv2_obj::prepare_for_sleep(source);
 SafeWait wait;
 if(!wait||!core.enter(source.id)||!wait.finish())return false;
 return !source.check_state();
}
bool instruction(spu_thread& source,Completion completion) {
 if(!native_spu_vertical::enabled())return true;
 auto& core=native_scheduler::schedule;
 native_spu_vertical::require_healthy();
 std::string error;
 if(!actual_spu(source)||!native_cpu_source::valid(source,error))
  return reject(error.empty()?"SPU instruction outside actual Native SPU owner":error.c_str());
 // Incomplete Native channel work must not advance logical instruction time.
 // Its prepare/commit/wake hook is separate; this function does not fake it.
 if(completion==Completion::retry)return native_spu_vertical::retry_wait(source);
 if(completion!=Completion::completed)return reject("unknown Native opcode completion");
 if(source.is_stopped()||(source.state&cpu_flag::ret)) {
  // Preserve owner through actual Native cpu_return/group wake cleanup.
  return core.charge(source.id)!=DeterministicScheduler::Tick::cancelled;
 }

 if(!native_scheduler::service_cpu_events(source,error))return reject(error.c_str());
 const auto charged=core.charge(source.id);
 if(charged==DeterministicScheduler::Tick::cancelled||
    !native_scheduler::deliver_deadlines(static_cast<cpu_thread&>(source)))return false;
 if(!native_replay::checkpoint(static_cast<cpu_thread&>(source))||
    !native_boundary::poll(static_cast<cpu_thread&>(source)))return false;
 // Actual ret/stop cleanup, including group joins/wakes, still owns this token.
 if(source.is_stopped()||(source.state&cpu_flag::ret))return true;
 if(charged==DeterministicScheduler::Tick::running&&!core.requires_handoff(source.id))return true;
 lv2_obj::prepare_for_sleep(source);
 if(!core.begin_handoff(source.id))return false;
 SafeWait wait;
 if(!wait||!core.await(source.id)||!wait.finish())return false;
 return !source.check_state();
}
bool after_cpu_return(spu_thread& source) {
 if(!native_spu_vertical::enabled())return true;
 if(!actual_spu(source))return reject("SPU return requires actual Native SPU class");
 auto& core=native_scheduler::schedule;
 if(!core.is_owner(source.id))return reject("Native SPU return lost causal owner before group cleanup");
 // Native fast calls (STOP 2) return without stopping/releasing the SPU object.
 if(!source.is_stopped())return true;
 if(!native_scheduler::deliver_deadlines(static_cast<cpu_thread&>(source),true))return false;
 lv2_obj::prepare_for_sleep(source);
 return core.stop_spu(source.id);
}
bool retire_dormant(uint32_t id) {
 if(!native_spu_vertical::enabled())return true;
 return native_scheduler::schedule.retire_inactive_spu(id);
}
}

namespace emucap_rpcs3::native_spu_vertical {
namespace {
std::atomic<bool> profile_activated{false};
void mark_failure(cpu_thread&,const std::string&,bool) noexcept;
bool waiting_inbound(spu_thread&);
[[noreturn]] void unsupported(const std::string& why) {
 throw std::runtime_error("unbound Native SPU vertical route: "+why);
}
// Short real Native metadata cut only. No FXO/IDM lock survives Native waits,
// handoffs, AV handling or the DMA body. No all-writer/capture claim is made.
class SourceCut {
 native_fxo_lifetime::Reader fxo_;
 std::shared_lock<::shared_mutex> idm_;
 cpu_thread* source_;
 std::thread::id thread_=std::this_thread::get_id();
public:
 explicit SourceCut(cpu_thread& source):idm_(id_manager::g_mutex,std::defer_lock),source_(&source) {
  if(get_current_cpu_thread()!=source_||!native_scheduler::physical_owner(source.id))
   unsupported("no actual current CPU/physical Core owner");
  std::string error;
  if(!native_fxo_lifetime::try_read(fxo_,error))unsupported(error);
  if(Emu.DeserialManager())unsupported("Native deserialization");
  if(!idm_.try_lock())unsupported("Native IDM metadata cut busy");
  verify();
 }
 void verify()const {
  if(thread_!=std::this_thread::get_id()||get_current_cpu_thread()!=source_||
     !fxo_.valid()||!idm_.owns_lock()||!native_scheduler::physical_owner(source_->id))
   unsupported("Native source cut revoked");
  if(source_->get_class()==thread_class::ppu) {
   const auto* actual=idm::check_unlocked<named_thread<ppu_thread>>(source_->id);
   if(!actual||static_cast<const ppu_thread*>(actual)!=source_)unsupported("source PPU IDM identity");
  }else if(source_->get_class()==thread_class::spu) {
   const auto* actual=idm::check_unlocked<named_thread<spu_thread>>(source_->id);
   if(!actual||static_cast<const spu_thread*>(actual)!=source_)unsupported("source SPU IDM identity");
  }else unsupported("source is neither actual PPU nor SPU");
 }
 uint64_t epoch()const{return fxo_.epoch();}
 void target(spu_thread& target)const {
  verify();const auto* actual=idm::check_unlocked<named_thread<spu_thread>>(target.id);
  if(!actual||static_cast<const spu_thread*>(actual)!=&target)unsupported("target SPU IDM identity");
 }
};
void actual_self(spu_thread& source) {
 if(cpu_thread::get_current<spu_thread>()!=&source)unsupported("foreign Native SPU frame");
 SourceCut cut(source);cut.target(source);
 if(source.get_type()!=spu_type::threaded||!source.group)unsupported("raw or isolated SPU");
 if(source.interrupts_enabled||source.ch_events.load().mask)unsupported("SPU interrupts/event-mask path");
}
bool dma_command(uint32_t command) {
 switch(command&0xffu) {
 case MFC_GET_CMD:case MFC_GETB_CMD:case MFC_GETF_CMD:
 case MFC_PUT_CMD:case MFC_PUTB_CMD:case MFC_PUTF_CMD:return true;
 default:return false;
 }
}
}
uint32_t construct_id(uint32_t id,lv2_spu_group* group,bool isolated) {
 if(!native_spu_vertical::enabled())return id;
 // This exact ordinary-constructor seam executes under the real IDM writer;
 // never try to recursively acquire IDM. No FXO/IDM object is borrowed here.
 auto* creator=cpu_thread::get_current<ppu_thread>();
 if(!creator||!native_scheduler::physical_owner(creator->id))unsupported("SPU construction outside actual PPU owner");
 native_profile::Receipt profile;std::string error;
 if(!native_profile::read(profile,error))unsupported(error);
 if(!group||isolated)unsupported("raw/isolated construction");
 if(group->name.ends_with("CellSpursKernelGroup"))unsupported("SPURS/fast-call context");
 if(!native_scheduler::schedule.reserve(id,0,false,DeterministicScheduler::ActorClass::spu))
  unsupported("SPU dormant registration rejected");
 return id;
}
void guard_opcode(spu_thread& source,uint32_t opcode) {
 if(!native_spu_vertical::enabled())return;
 actual_self(source);
 const auto type=g_spu_itype.decode(opcode);
 switch(type) {
 case spu_itype::HEQ:case spu_itype::HEQI:case spu_itype::HGT:case spu_itype::HGTI:
 case spu_itype::HLGT:case spu_itype::HLGTI:case spu_itype::STOPD:
 case spu_itype::IRET:unsupported("HALT/STOPD/interrupt return");
 default:break;
 }
}
void guard_read(spu_thread& source,uint32_t channel) {
 if(!native_spu_vertical::enabled())return;
 actual_self(source);
 switch(channel) {
 case SPU_RdInMbox:case MFC_RdTagStat:case MFC_RdTagMask:return;
 default:unsupported("read channel "+std::to_string(channel));
 }
}
void guard_write(spu_thread& source,uint32_t channel,uint32_t value) {
 if(!native_spu_vertical::enabled())return;
 actual_self(source);
 switch(channel) {
 case SPU_WrOutMbox:case MFC_LSA:case MFC_EAH:case MFC_EAL:case MFC_Size:
 case MFC_TagID:case MFC_WrTagMask:case MFC_WrTagUpdate:return;
 case MFC_Cmd:
  if(!dma_command(value))unsupported("MFC list/atomic/start/result command");
  if(source.mfc_size||source.mfc_fence||source.mfc_barrier)unsupported("preexisting pending MFC queue");
  if(source.ch_mfc_cmd.eah)unsupported("64-bit MFC effective address");
  return;
 default:unsupported("write channel "+std::to_string(channel));
 }
}
void guard_stop(spu_thread& source,uint32_t code) {
 if(!native_spu_vertical::enabled())return;
 actual_self(source);
 if(code!=SYS_SPU_THREAD_STOP_THREAD_EXIT)unsupported("STOP code "+std::to_string(code));
}
void guard_fast_call(spu_thread&) {
 if(native_spu_vertical::enabled())unsupported("fast_call before PC/register mutation");
}
[[noreturn]] void reject_escape(spu_thread&) {
 // Every reached vertical non-C++ escape fails before the Native assembly jump;
 // ordinary unwind restores opcode metadata. No RAII longjmp claim is made.
 unsupported("non-C++ escape before Native assembly");
}
void mailbox_written(ppu_thread& writer,spu_thread& target) {
 if(!native_spu_vertical::enabled())return;
 {
  SourceCut cut(writer);cut.target(target);
  // Original push() has already published actual payload/jostling state.
  if((target.status_npc.load().status&SPU_STATUS_RUNNING)&&!(target.state&cpu_flag::stop)&&waiting_inbound(target)) {
   if(!native_scheduler::schedule.make_runnable(target.id))unsupported("mailbox logical wake");
  } // Native preload/next-run mailbox writes do not turn a dormant actor ready.
 }
}
void retire(ppu_thread& creator,spu_thread& target) {
 if(!native_spu_vertical::enabled())return;
 {SourceCut cut(creator);cut.target(target);}
 if(!native_scheduler::schedule.retire_inactive_spu(target.id))unsupported("dormant destruction");
}
struct DmaBytes::State {
 spu_thread* source=nullptr;DeterministicScheduler::DeviceEvent event{};
 uint64_t fxo_epoch=0;int exceptions=0;
};
DmaBytes::DmaBytes(spu_thread* source,const spu_mfc_cmd& args,uint8_t* ls) {
 if(!native_spu_vertical::enabled())return;
 if(!source||cpu_thread::get_current<spu_thread>()!=source||
    !native_spu_opcode::owns(source->id)||ls!=source->ls)
  unsupported("DMA outside one actual SPU opcode frame");
 actual_self(*source);
 if(!dma_command(args.cmd)||args.eah||!args.size||args.size>0x4000||
    (args.lsa&0x3ffffu)+args.size>SPU_LS_SIZE||args.eal>=0xc0000000u)
  unsupported("DMA command/LS span/MMIO or non-main-RAM route");
 const bool get=(args.cmd&~(MFC_BARRIER_MASK|MFC_FENCE_MASK))==MFC_GET_CMD;
 if(!vm::check_addr(args.eal,get?vm::page_readable:vm::page_writable,args.size))
  unsupported("DMA unmapped/protected Native fault route");
 auto value=std::make_unique<State>();value->source=source;value->exceptions=std::uncaught_exceptions();
 {SourceCut cut(*source);cut.target(*source);value->fxo_epoch=cut.epoch();}
 auto& core=native_scheduler::schedule;const auto position=core.position();
 if(position.sequence==UINT64_MAX)unsupported("DMA causal event id overflow");
 value->event={5,position.sequence+1,position.tick};
 if(!core.begin_inline_dma5(source->id,value->event))
  unsupported("DMA byte entry overlaps foreign due/inflight/transaction state");
 state_=std::move(value);
}
DmaBytes::~DmaBytes() noexcept {
 if(!state_)return;
 if(std::uncaught_exceptions()!=state_->exceptions) {
  mark_failure(*state_->source,"",true);return; // EH wrapper records original cause; retain owner until actual cleanup.
 }
 try {
  SourceCut cut(*state_->source);cut.target(*state_->source);
  if(cut.epoch()!=state_->fxo_epoch)unsupported("DMA FXO epoch changed during Native body");
  // Only actual transfer return is certified. No MFC queue/tag writes or wake.
  if(!native_scheduler::schedule.complete_device_event(state_->source->id,state_->event))
   unsupported("DMA byte completion rejected");
 }catch(const std::exception& error) {
  std::fprintf(stderr,"[emucap-native-dma] %s\n",error.what());mark_failure(*state_->source,error.what(),true);
 }
}
}

namespace emucap_rpcs3::native_spu_vertical {
namespace {
struct Wait {uint32_t channel=0,pc=0,value=0;bool writing=false;};
struct Failure {std::string cause;bool partial=false,cleaned=false;};
struct Registry {std::mutex mutex;std::map<uint32_t,Wait> waits;std::map<uint32_t,Failure> failures;};
Registry& registry(){static auto* value=new Registry;return *value;}
void mark_failure(cpu_thread& source,const std::string& cause,bool partial) noexcept {
 try {
  auto& r=registry();std::lock_guard lock(r.mutex);
  auto& record=r.failures[source.id];record.partial|=partial;
  if(record.cause.empty()&&!cause.empty())record.cause=cause; // preserve first real cause
 }catch(...){std::fputs("Native SPU failure metadata allocation failed\n",stderr);}
}
bool channel_ready(spu_thread& source,uint32_t channel,bool writing) {
 if(writing) {
  if(channel==SPU_WrOutMbox)return source.ch_out_mbox.get_count()==0;
  return true;
 }
 if(channel==SPU_RdInMbox)return source.ch_in_mbox.get_count()!=0;
 if(channel==MFC_RdTagStat)return source.ch_tag_stat.get_count()!=0;
 return true;
}
bool waiting_inbound(spu_thread& source) {
 auto& r=registry();std::lock_guard lock(r.mutex);const auto found=r.waits.find(source.id);
 return found!=r.waits.end()&&!found->second.writing&&found->second.channel==SPU_RdInMbox&&source.ch_in_mbox.get_count()!=0;
}
bool defer_or_enter(spu_thread& source,uint32_t channel,uint32_t value,bool writing) {
 auto& r=registry();std::lock_guard lock(r.mutex);
 const auto found=r.waits.find(source.id);
 if(found!=r.waits.end()&&(found->second.channel!=channel||found->second.writing!=writing||
    found->second.pc!=source.pc||(writing&&found->second.value!=value)))
  unsupported("deferred Native opcode reentry changed actor/channel/PC/value");
 if(channel_ready(source,channel,writing)) {
  if(found!=r.waits.end())r.waits.erase(found);return true;
 }
 // No channel/jostling/Native wait publication has happened. This is only a
 // retry descriptor; Frame.finish(retry) occurs before Core wait/service.
 r.waits[source.id]={channel,source.pc,value,writing};return false;
}
}
bool before_read(spu_thread& source,uint32_t channel) {
 if(!native_spu_vertical::enabled())return true;
 guard_read(source,channel);return defer_or_enter(source,channel,0,false);
}
bool before_write(spu_thread& source,uint32_t channel,uint32_t value) {
 if(!native_spu_vertical::enabled())return true;
 guard_write(source,channel,value);return defer_or_enter(source,channel,value,true);
}
bool retry_wait(spu_thread& source) {
 if(!native_spu_vertical::enabled())return true;
 if(native_spu_opcode::depth()!=0)unsupported("retry wait before actual opcode frame closed");
 require_healthy();actual_self(source);
 Wait deferred;
 {
  auto& r=registry();std::lock_guard lock(r.mutex);
  const auto found=r.waits.find(source.id);
  if(found==r.waits.end())unsupported("Native retry without side-effect-free continuation");
  deferred=found->second;
 }
 if(deferred.pc!=source.pc)unsupported("retry continuation PC changed");
 if(channel_ready(source,deferred.channel,deferred.writing)||source.is_stopped())return true;
 auto& core=native_scheduler::schedule;
 lv2_obj::prepare_for_sleep(source);
 if(!core.prepare_wait(source.id))unsupported("retry wait prepare");
 for(;;) {
  if(!native_scheduler::deliver_deadlines(static_cast<cpu_thread&>(source),true))unsupported("retry due-device settlement");
  if(!native_replay::checkpoint_wait(static_cast<cpu_thread&>(source))||
     !native_boundary::poll_wait(static_cast<cpu_thread&>(source))||!ThreadActor::checkpoint())
   unsupported("retry boundary cancelled");
  if(channel_ready(source,deferred.channel,deferred.writing)||source.is_stopped())
   if(!core.make_runnable(source.id))unsupported("retry readiness publication");
  const auto before=core.now();bool ready=false;
  if(!core.advance_device_wait(source.id,ready))unsupported("retry deadline advance");
  if(core.now()==before)break;
 }
 if(!core.commit_wait(source.id))unsupported("retry wait commit");
 SafeWait wait;
 if(!wait||!core.await(source.id)||!wait.finish()) {
  if(source.is_stopped())return false;
  unsupported("retry wait cancelled without Native stop");
 }
 return !source.check_state(); // actual Native counter/state restoration
}
void reject_partial_wait(cpu_thread& source) {
 if(enabled()&&source.get_class()==thread_class::spu)
  unsupported("post-publication Native channel wait; no fake retry/continuation");
}
void mailbox_write_begin(ppu_thread& writer,spu_thread& target) {
 if(!native_spu_vertical::enabled())return;
 SourceCut cut(writer);cut.target(target);
}
void record_exception(cpu_thread& source,const std::string& cause) noexcept {
 if(profile_activated.load())mark_failure(source,cause,false);
}
void require_healthy() {
 if(!native_spu_vertical::enabled())return;
 auto& r=registry();std::lock_guard lock(r.mutex);
 if(!r.failures.empty()) {
  const auto& f=r.failures.begin()->second;
  unsupported(f.cause.empty()?"Native failure propagating; cleanup pending":f.cause);
 }
}
bool capture_allowed(std::string& error) {
 if(!native_spu_vertical::enabled()){error.clear();return true;}
 auto& r=registry();std::lock_guard lock(r.mutex);
 if(!r.failures.empty()) {
  const auto& f=r.failures.begin()->second;
  error="poisoned Native operation: "+(f.cause.empty()?std::string("exception propagating"):f.cause)+
    (f.cleaned?" (actual cleanup observed)":" (actual cleanup pending)");return false;
 }
 if(native_spu_opcode::active_count()!=0||!native_scheduler::schedule.dma5_idle_for_observation()) {
  error="Native opcode/byte delivery is not a capture boundary";return false;
 }
 error.clear();return true;
}
void thread_cleanup(cpu_thread& source) noexcept {
 if(!profile_activated.load())return;
 bool terminal=false;
 try {
  auto& r=registry();
  {
   std::lock_guard lock(r.mutex);auto found=r.failures.find(source.id);
   if(found!=r.failures.end()){found->second.cleaned=true;terminal=true;}
   else if(source.get_class()==thread_class::spu&&native_scheduler::physical_owner(source.id)) {
    if(!(source.state&cpu_flag::exit)) {
     auto& f=r.failures[source.id];f.cause="Native CPU departed while owning unfinished Core state";f.cleaned=true;
    }
    terminal=true;
   }
   r.waits.erase(source.id); // actual Native CPU VM/counter cleanup already ran
  }
  if(terminal)native_scheduler::cancel(); // no fabricated completion/tag/wake
 }catch(...){std::fputs("Native Core cleanup failed\n",stderr);native_scheduler::cancel();}
}
std::vector<std::pair<std::string,uint64_t>> semantic_words() {
 if(!enabled())return {};
 auto& r=registry();std::lock_guard lock(r.mutex);
 std::vector<std::pair<std::string,uint64_t>> result{{"spu_vertical.schema",1},{"spu_vertical.retry.count",r.waits.size()}};
 for(const auto& [id,w]:r.waits) {
  const auto p="spu_vertical.retry."+std::to_string(id)+".";
  result.emplace_back(p+"channel",w.channel);result.emplace_back(p+"pc",w.pc);
  result.emplace_back(p+"value",w.value);result.emplace_back(p+"writing",w.writing);
 }
 return result;
}
void run_cpu(cpu_thread& source,NativeBody body,void* context) {
 // EH owner is outside the unmodified Native -fno-exceptions callback.
 ThreadActor actor(source.get_class()==thread_class::rsx?nullptr:emucap_rpcs3_pause_coordinator());
 if(!actor)return;
 try{(void)enabled();body(context);}
 catch(const std::exception& error){record_exception(source,error.what());throw;}
 catch(...){record_exception(source,"non-std Native CPU exception");throw;}
}
void run_dma(spu_thread* source,const spu_mfc_cmd& args,uint8_t* ls,NativeBody body,void* context) {
 try {
  {DmaBytes transfer(source,args,ls);body(context);}
  require_healthy();
 }catch(const std::exception& error) {
  if(source)record_exception(*source,error.what());throw;
 }catch(...) {
  if(source)record_exception(*source,"non-std Native DMA exception");throw;
 }
}
}
namespace emucap_rpcs3::native_spu_opcode {
size_t depth() noexcept{return native_spu_opcode_state::depth();}
size_t active_count() noexcept{return native_spu_opcode_state::active_frames.load();}
bool owns(uint32_t actor) noexcept{return native_spu_opcode_state::Frame::owns(actor);}
void mark(uint32_t actor,native_spu_execution::Completion completion){if(native_spu_vertical::enabled())native_spu_opcode_state::mark(actor,completion);}
void reject_nested_fast_call(){native_spu_opcode_state::reject_nested_fast_call();}
bool execute(spu_thread& source,NativeBody body,void* context) {
 if(!native_spu_vertical::enabled()){body(context);return true;}
 try {
  native_spu_execution::Completion completion;
  {native_spu_opcode_state::Frame frame(source.id);body(context);completion=frame.finish();}
  // No SPU opcode frame remains while controller/device/replay work runs.
  return native_spu_execution::instruction(source,completion);
 }catch(const std::exception& error){native_spu_vertical::record_exception(source,error.what());throw;}
 catch(...){native_spu_vertical::record_exception(source,"non-std Native opcode exception");throw;}
}
}

namespace emucap_rpcs3::native_spu_vertical {
bool join_wait(ppu_thread& source) {
 if(!native_spu_vertical::enabled())return true;
 if(!native_scheduler::begin_event_wait(source))return false;
 SafeWait wait;
 return wait&&native_scheduler::await_native_wait(source.id)&&wait.finish();
}
}

namespace emucap_rpcs3::native_spu_vertical {
bool enabled() {
#ifndef EMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1
 return false;
#else
 if(!native_scheduler::enabled())return false;
 native_profile::Resolved resolved;native_profile::Receipt receipt;std::string error;
 if(!native_profile::read_resolved(resolved,receipt,error))throw std::runtime_error(error);
 if(resolved.spu_vertical_policy==1){profile_activated=true;return true;}
 return false;
#endif
}
}
#ifdef EMUCAP_RPCS3_NATIVE_SPU_VERTICAL_V1
extern "C" __attribute__((used,retain)) const char* emucap_native_spu_vertical_abi_v1() {
 return "emucap-native-spu-mailbox-dma-exit-v1";
}
#endif
