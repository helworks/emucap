// First native integration layer. Logical HLE waits/time sources are added by
// the development hook pass before this can be enabled in a real guest session.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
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
bool reacquire(ppu_thread& ppu) {
  // Restores the upstream CPU counter and handles native suspend/memory flags
  // before returning to command consumption or the next PPC instruction.
  return !ppu.check_state();
}
bool synchronize_timers(ppu_thread& source) {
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
bool synchronize_vblank(ppu_thread& source) {
  std::optional<uint64_t> deadline;std::string error;
  if(!native_vblank::synchronize(source,schedule.now(),deadline,error)) {
    std::fprintf(stderr,"[emucap-native-vblank] %s\n",error.c_str());schedule.cancel();return false;
  }
  if(deadline)return schedule.set_device_event(source.id,{2,1,*deadline});
  return schedule.cancel_device_event(source.id,2,1);
}
bool deliver_deadlines(ppu_thread& source, bool blocked=false) {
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
bool can_reacquire(ppu_thread& source) {return !source.is_stopped()&&!(source.state & cpu_flag::ret)&&!schedule.requires_handoff(source.id);}
bool read_actual_delegate(CoreTurn& output) {
  const auto actual=schedule.actual_device_delegate();
  if(!actual)return false;
  output={actual->source,actual->event.domain,actual->event.id,actual->event.deadline,actual->tick,actual->sequence};
  return true;
}
Checkpoint checkpoint() {
  const auto position = schedule.position();
  return {position.tick, position.actor, position.sequence};
}
std::vector<std::pair<std::string, uint64_t>> semantic_words() {
  auto words = schedule.semantic_words();
  const auto vblank=native_vblank::semantic_words();words.insert(words.end(),vblank.begin(),vblank.end());
  if(native_rsx_turn::enabled()) {
    const auto rsx=native_rsx_turn::semantic_words();words.insert(words.end(),rsx.begin(),rsx.end());
  }
  words.emplace_back("clock.ticks_per_us", 80);
  words.emplace_back("clock.epoch_seconds", 1704067200);
  return words;
}
}
