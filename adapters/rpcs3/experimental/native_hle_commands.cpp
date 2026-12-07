// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_cpu_source.h"
#include "native_hle_commands.h"
#include "hle_command_ledger.h"
#include "native_scheduler.h"
#include "emucap_rpcs3_observation_guard.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include "Emu/IdManager.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/System.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <shared_mutex>
#include <fstream>
#include <thread>
#include <cstdio>

namespace emucap_rpcs3::native_hle_commands {
namespace {
std::mutex gate;
std::atomic<ppu_thread*> target{nullptr};
::rsx::thread* renderer = nullptr;
hle_command::Ledger ledger;
bool boot_admitted=false, publishing=false, command_registered=false, native_slept=false;
thread_local ppu_thread* borrowed=nullptr;
bool published=false;
bool probes_done=false;
unsigned invalid_probes=0;
[[noreturn]] void reject(const char* reason) { throw std::runtime_error(reason); }
bool probe_enabled() { const char* p=std::getenv("EMUCAP_RPCS3_HLE_CAPABILITY_TEST");return p&&*p; }
void expect_producer_rejection(ppu_thread& ppu,std::initializer_list<cmd64> commands) {
  bool rejected=false;
  try { ppu.cmd_list(commands); } catch(const std::runtime_error&) { rejected=true; }
  if(!rejected)reject("invalid actual Native GCM command producer was accepted");
}
void probe_before_post(::rsx::thread& owner,ppu_thread& ppu,uint32_t opd) {
  if(!probe_enabled()||probes_done)return;
  const auto count=owner.vblank_count.load();
  // These call the REAL patched Native method. Each must fail before its
  // push_begin, with exactly the same locked queue/counter and unspent budget.
  expect_producer_rejection(ppu,{{ppu_cmd::sleep,0}});
  expect_producer_rejection(ppu,{{ppu_cmd::set_args,2},u64{1},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,0}});
  expect_producer_rejection(ppu,{{ppu_cmd::set_args,1},u64{2},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,0}});
  expect_producer_rejection(ppu,{{ppu_cmd::set_args,1},u64{1},{ppu_cmd::lle_call,opd^4},{ppu_cmd::sleep,0}});
  expect_producer_rejection(ppu,{{ppu_cmd::set_args,1},u64{1},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,1}});
  expect_producer_rejection(ppu,{{ppu_cmd::set_gpr,1},u64{1},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,0}});
  // Real other PPU retained by this post's IDM read lock. The constructor
  // must reject a mismatched borrowed target BEFORE trying to lock our gate.
  ppu_thread* other=nullptr;
  idm::select<named_thread<ppu_thread>>([&](u32,ppu_thread& candidate){if(&candidate!=&ppu&&!other)other=&candidate;},idm::unlocked);
  if(!other)reject("GCM wrong-target probe lacks a pinned other native PPU");
  const auto other_size=other->cmd_queue.size(),other_pop=other->cmd_queue.peek();
  expect_producer_rejection(*other,{{ppu_cmd::set_args,1},u64{1},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,0}});
  if(other->cmd_queue.size()!=other_size||other->cmd_queue.peek()!=other_pop)
    reject("wrong-target GCM command producer changed the other native queue");
  if(owner.vblank_count.load()!=count||ppu.cmd_queue.size()||ppu.cmd_queue.peek()||published)
    reject("rejected GCM command capability mutated its native queue/counter/budget");
  invalid_probes=7;
}
void probe_after_release(::rsx::thread& owner,ppu_thread& ppu,uint32_t opd) {
  if(!probe_enabled()||probes_done)return;
  // No real queue/context/IDM lock or borrowed capability may survive here.
  // The source's delegated Core transaction still excludes Guest consumption.
  if(borrowed||publishing)reject("GCM command capability escaped its post frame");
  const auto size=ppu.cmd_queue.size(),pop=ppu.cmd_queue.peek();
  const auto count=owner.vblank_count.load();
  expect_producer_rejection(ppu,{{ppu_cmd::set_args,1},u64{1},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,0}});
  bool foreign_rejected=false;
  std::thread foreign([&]{
    try { expect_producer_rejection(ppu,{{ppu_cmd::set_args,1},u64{1},{ppu_cmd::lle_call,opd},{ppu_cmd::sleep,0}});foreign_rejected=true; }
    catch(...) { foreign_rejected=false; }
  });
  foreign.join();
  if(!foreign_rejected||ppu.cmd_queue.size()!=size||ppu.cmd_queue.peek()!=pop||owner.vblank_count.load()!=count)
    reject("foreign/stale GCM producer changed native state");
  std::ofstream out(std::getenv("EMUCAP_RPCS3_HLE_CAPABILITY_TEST"));
  out<<"{\"invalid_command_lists_rejected\":"<<invalid_probes
     <<",\"actual_duplicate_rejected\":true,\"stale_producer_rejected\":true,\"foreign_thread_rejected\":true"
       ",\"wrong_target_rejected_before_lock\":true,\"locks_released_before_foreign_join\":true,\"native_queue_and_counter_unchanged_by_probes\":true}\n";
  if(!out)reject("GCM capability proof could not be persisted");
  probes_done=true;
}
bool reset_fifo(const ppu_thread& ppu) {
  if(ppu.cmd_queue.size()||ppu.cmd_queue.peek())return false;
  // The trusted nonallocating getter is supplied by the PPU-control overlay.
  for(unsigned i=0;i<4;++i) {
    const auto* cell=ppu.cmd_queue.emucap_peek(i);
    if(!cell||cell->load())return false;
  }
  return true;
}
bool identity(const ::rsx::thread& owner) {
  const auto* ppu=target.load(std::memory_order_acquire);
  return renderer==&owner && ::rsx::get_current_renderer()==&owner && ppu &&
    owner.intr_thread.get()==ppu && ppu->is_interrupt_thread;
}
}
bool enabled() {
  static const bool value=[] {
    const auto* text=std::getenv("EMUCAP_RPCS3_HLE_VBLANK");
    return text&&std::strcmp(text,"development-static-ppu")==0;
  }();
  return value&&native_scheduler::enabled();
}
bool tracked(const ppu_thread& ppu) { return enabled()&&target.load(std::memory_order_acquire)==&ppu; }
void created(::rsx::thread& owner,ppu_thread& ppu) {
  if(!enabled())return;
  std::lock_guard lock(gate);
  if(target.load()||!ppu.is_interrupt_thread||!reset_fifo(ppu))reject("GCM interrupt birth is not a unique empty native queue");
  renderer=&owner;
  target.store(&ppu,std::memory_order_release);
}
template<class NativeCpu> static bool synchronize_source(NativeCpu& source,std::string& error) {
  if(!enabled()||!target.load(std::memory_order_acquire))return true;
  auto* owner=::rsx::get_current_renderer();
  if(!owner){error="GCM command renderer disappeared";return false;}
  {
    std::lock_guard lock(gate);
    if(!identity(*owner)){error="GCM interrupt identity changed";return false;}
    if(boot_admitted)return true;
  }
  // This is reached only after the HLE creator and its locks have returned.
  // Native startup supplies the fact; no host deadline or clock advancement.
  lv2_obj::prepare_for_sleep(source);
  SafeWait wait;
  if(!wait){error="GCM renderer startup cancelled";return false;}
  while(!owner->is_initialized && !owner->is_stopped() && !source.is_stopped()) {
    if(owner->external_interrupt_lock) { error="GCM startup entered under external renderer hold"; return false; }
    thread_ctrl::wait_for(1000);
  }
  if(!wait.finish()||!owner->is_initialized||source.is_stopped()){error="GCM renderer did not finish real startup";return false;}
  auto pinned=owner->intr_thread;
  {
    std::lock_guard lock(gate);
    if(!identity(*owner)||!pinned||pinned->is_stopped()){error="GCM interrupt cannot be admitted";return false;}
    boot_admitted=true;
  }
  // No gate/context/IDM lock is retained through native scheduler callbacks.
  lv2_obj::awake(pinned.get());
  return !source.check_state();
}
QueueGuard::QueueGuard(ppu_thread& ppu):ppu_(&ppu),lock_(gate,std::defer_lock) {
  if(enabled()) {
    if(borrowed&&borrowed!=&ppu)reject("borrowed GCM command capability has a different native target");
    if(!borrowed)lock_.lock();
  }
}
void QueueGuard::producer(std::initializer_list<cmd64> list) {
  if(!tracked(*ppu_))return;
  auto fail=[&](const char* reason) {
    // The REAL caller PPUThread.cpp is compiled -fno-exceptions. Its local
    // QueueGuard destructor cannot be relied upon when we throw across it.
    // Release only our ordinary owned gate; a borrowed transaction retains its
    // worker's real locks until that exception is caught outside the Native TU.
    if(lock_.owns_lock())lock_.unlock();
    reject(reason);
  };
  if(borrowed!=ppu_||!publishing||published||list.size()!=4)
    fail("unowned GCM interrupt command producer rejected before queue reservation");
  const auto* p=list.begin();
  if(p[0].arg1<ppu_cmd>()!=ppu_cmd::set_args||p[0].arg2<u32>()!=1||p[1].as<u64>()!=1||
     p[2].arg1<ppu_cmd>()!=ppu_cmd::lle_call||p[2].arg2<u32>()!=ledger.opd()||
     p[3].arg1<ppu_cmd>()!=ppu_cmd::sleep||p[3].arg2<u32>()!=0)
    fail("GCM publication does not match its exact native command capability");
  published=true;
}
cmd64 wait(ppu_thread& ppu) {
  for(;;) {
    if(!native_scheduler::admit(ppu)||!ThreadActor::checkpoint())return {};
    bool after_sleep;
    {std::lock_guard lock(gate);after_sleep=ledger.stage()==hle_command::Ledger::Stage::sleeping;}
    // Actual LV2 admission publishes signal and removes suspend. Consume that
    // native wake/restore VM+CPU counter outside the gate, before sleeping again.
    // The native sleep command already suspended us: checking there would wait
    // for the event which this Core transaction still has to register/deliver.
    if(!after_sleep&&ppu.check_state())return {};
    {
      std::unique_lock lock(gate);
      if(!tracked(ppu))reject("GCM command waiter lost native identity");
      const auto pos=ppu.cmd_queue.peek();
      const auto* cell=ppu.cmd_queue.emucap_peek(pos);
      if(!cell)reject("GCM command consumer requires an unallocated FIFO block");
      if(const auto cmd=cell->load()) {
        hle_command::Ledger::Command kind;
        switch(cmd.arg1<ppu_cmd>()) {
        case ppu_cmd::set_args:kind=hle_command::Ledger::Command::args;break;
        case ppu_cmd::lle_call:kind=hle_command::Ledger::Command::call;break;
        case ppu_cmd::sleep:kind=hle_command::Ledger::Command::sleep;break;
        default:reject("unsupported GCM interrupt command head");
        }
        if(!ledger.consume(kind))reject("GCM interrupt command order is invalid");
        command_registered=false;
        return ppu.cmd_queue[pos].exchange(cmd64{});
      }
      if(ppu.is_stopped())return {};
      const bool slept=ledger.stage()==hle_command::Ledger::Stage::sleeping;
      ppu.cmd_notify=0;
      // Native sleep is already performed by ppu_cmd::sleep for later batches.
      if(slept&&!native_slept)reject("GCM sleep command did not withdraw the native PPU");
      if(!slept&&!lv2_obj::sleep(ppu))reject("GCM initial native command sleep was rejected");
      if(!ledger.wait(reset_fifo(ppu)))reject("GCM command wait has unfinished callback or nonreset FIFO");
      if(!native_scheduler::prepare_command_wait(ppu))return {};
      command_registered=true;
    }
    // In particular, due VBlank delivery may reacquire the gate. ALL native
    // and queue locks must be gone before settling/committing the Core wait.
    if(!native_scheduler::commit_command_wait(ppu))return {};
    SafeWait native_wait;
    if(!native_wait||!native_scheduler::await_native_wait(ppu.id)||!native_wait.finish())return {};
  }
}
void returned(ppu_thread& ppu) {
  if(!tracked(ppu))return;
  std::lock_guard lock(gate);
  if(!ledger.returned())reject("GCM callback return lacks matching native fast_call entry");
}
bool sleep(ppu_thread& ppu) {
  const bool withdrawn=lv2_obj::sleep(ppu);
  std::lock_guard lock(gate);
  if(!withdrawn||!tracked(ppu)||ledger.stage()!=hle_command::Ledger::Stage::sleeping||
     !(ppu.state&cpu_flag::suspend))return false;
  native_slept=true;return true;
}
bool post(::rsx::thread& owner,uint64_t native_us,const std::function<void(uint64_t)>& original,std::string& error) {
  if(!enabled()){error="HLE VBlank command profile is not enabled";return false;}
  auto pinned=owner.intr_thread;
  {
    std::unique_lock<shared_mutex> context(owner.sys_rsx_mtx,std::try_to_lock);
    std::shared_lock<shared_mutex> idm(id_manager::g_mutex,std::try_to_lock);
    std::unique_lock lock(gate,std::try_to_lock);
    auto no=[&](const char* reason){
      error=reason;
      const char* path=std::getenv("EMUCAP_RPCS3_HLE_REJECTION");
      if(path&&*path) {
        const bool retained=context.owns_lock()&&idm.owns_lock()&&lock.owns_lock()&&pinned;
        const std::string tmp=std::string(path)+".tmp";
        std::ofstream out(tmp);
        out<<"{\"rejected_before_post\":true,\"reason\":\""<<reason<<"\",\"deadline_us\":"<<native_us
           <<",\"native_count\":"<<owner.vblank_count.load()<<",\"retained_queue_fields\":"<<(retained?"true":"false");
        if(retained)out<<",\"queue_size\":"<<pinned->cmd_queue.size()<<",\"pop\":"<<pinned->cmd_queue.peek()
          <<",\"posted\":"<<ledger.posted()<<",\"completed\":"<<ledger.completed();
        out<<"}\n";out.close();if(out)std::rename(tmp.c_str(),path);
      }
      return false;
    };
    if(!context||!idm||!lock)return no("HLE command producer/context/lifecycle writer is active");
    if(borrowed||get_current_cpu_thread()||!identity(owner)||!owner.isHLE||!owner.is_initialized||
       !owner.rsx_thread_running||!boot_admitted||!pinned||pinned->is_stopped())
      return no("HLE command renderer/interrupt lifecycle is unsupported");
    if(!owner.ctrl||owner.ctrl->get.load()!=owner.ctrl->put.load()||owner.flip_handler)
      return no("HLE command profile requires empty RSX FIFO and no flip handler");
    if(!ledger.idle()||!command_registered||!reset_fifo(*pinned))return no("HLE callback/command queue is busy before VBlank post");
    const auto handler=owner.vblank_handler.addr();
    if(handler) {
      if(handler<32||handler%4||!vm::check_addr(handler,vm::page_readable,8))return no("HLE callback OPD is unavailable");
      const auto entry=vm::_ref<be_t<u32>>(handler);
      const auto toc=vm::_ref<be_t<u32>>(handler+4);
      if(!entry||entry%4||!vm::check_addr(entry,vm::page_executable,4)||!vm::check_addr(toc,vm::page_readable,1))
        return no("HLE callback code/TOC mapping is unavailable");
      if(!ledger.publish(handler))return no("HLE callback publication is not idle");
      native_slept=false;
    }
    struct Reset {~Reset(){borrowed=nullptr;publishing=false;}} reset;
    borrowed=pinned.get();publishing=handler!=0;published=false;
    if(handler)probe_before_post(owner,*pinned,handler);
    original(native_us); // Native counter increment + exact tails/head publication.
    if(published!=(handler!=0))reject("native HLE post did not consume its unique command capability");
    if(handler&&probe_enabled()&&!probes_done) {
      const auto count=owner.vblank_count.load();
      const auto size=pinned->cmd_queue.size(),pop=pinned->cmd_queue.peek();
      expect_producer_rejection(*pinned,{{ppu_cmd::set_args,1},u64{1},{ppu_cmd::lle_call,handler},{ppu_cmd::sleep,0}});
      if(count!=owner.vblank_count.load()||size!=pinned->cmd_queue.size()||pop!=pinned->cmd_queue.peek())
        reject("duplicate GCM capability changed Native state");
    }
  }
  // Publication finishes before wake, and the auxiliary returns before Guest
  // executes. Never wait for a callback while retaining the delegated source.
  if(published)lv2_obj::awake(pinned.get());
  if(published)probe_after_release(owner,*pinned,ledger.opd());
  error.clear();return true;
}
bool idle() {
  if(!enabled())return true;
  std::lock_guard lock(gate);
  return !target.load()||(boot_admitted&&command_registered&&ledger.idle()&&!publishing);
}
bool capture(uint64_t generation,const std::function<bool()>& frozen,
             std::vector<std::pair<std::string,uint64_t>>& output,std::string& error) {
  if(!enabled())return true;
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,frozen);
  if(!guard.check(error))return false;
  std::vector<std::pair<std::string,uint64_t>> words;
  {
    std::unique_lock lock(gate,std::try_to_lock);
    if(!lock){error="HLE command writer is active at observation";return false;}
    auto put=[&](const char* key,uint64_t value){words.emplace_back(std::string("observation.hle_vblank.")+key,value);};
    put("schema",1);
    const auto* owner=::rsx::get_current_renderer();
    const auto* ppu=target.load();
    put("supported",owner&&ppu&&identity(*owner)&&boot_admitted);
    put("command_waiting",command_registered&&ledger.idle());
    put("fifo_empty",ppu&&reset_fifo(*ppu));
    put("callback_active",ledger.callback_active());
    put("publication_active",publishing);
    // Real gate excludes every recompiled native command producer/consumer.
    put("producer_exclusion",1);
    put("callbacks_completed",ledger.completed());
    put("callbacks_posted",ledger.posted());
    put("command_stage",static_cast<uint64_t>(ledger.stage()));
    put("interrupt_id",ppu?ppu->id:0);
  }
  if(!guard.check(error))return false;
  output=std::move(words);return true;
}
bool synchronize(ppu_thread& source,std::string& error) {return synchronize_source(source,error);}
bool synchronize(cpu_thread& source,std::string& error) {
 return native_cpu_source::valid(source,error)&&synchronize_source(source,error);
}

}
