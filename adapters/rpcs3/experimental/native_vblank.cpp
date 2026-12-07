// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_cpu_source.h"
#include "native_vblank.h"
#include "native_scheduler.h"
#include "native_hle_commands.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_process.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/IdManager.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/system_config.h"
#include "Utilities/Thread.h"
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <map>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>
#include <stdexcept>
namespace emucap_rpcs3::native_vblank {
// Raw PPC proof reads the actual low-level driver ABI, not a fabricated frame
// counter. Pin those addresses against the native C++ layout at compile time.
static_assert(offsetof(RsxDriverInfo,handler_queue)==0x12d0);
static_assert(offsetof(RsxDriverInfo,handlers)==0x12c0);
static_assert(offsetof(RsxDriverInfo,head)+sizeof(RsxDriverInfo::Head)+offsetof(RsxDriverInfo::Head,lastVTimeLow)==0x1114);
static_assert(offsetof(RsxDriverInfo,head)+sizeof(RsxDriverInfo::Head)+offsetof(RsxDriverInfo::Head,lastSecondVTime)==0x1118);
static_assert(offsetof(RsxDriverInfo,head)+sizeof(RsxDriverInfo::Head)+offsetof(RsxDriverInfo::Head,vBlankCount)==0x1128);
static_assert(offsetof(RsxDriverInfo,head)+sizeof(RsxDriverInfo::Head)+offsetof(RsxDriverInfo::Head,lastVTimeHigh)==0x1134);
namespace {
struct Task {
  uint64_t source=0,deadline=0;
  std::function<bool()> enter,leave;
  bool started=false,done=false,ok=false;
  std::string error;
};
// A capability is a stack object on the actual auxiliary worker, backed by
// three real native locks. It never crosses the mailbox or another OS thread.
// The queue lock remains held through native counter writes and the one send.
// Only queue::send's recursive acquisition and port-send's recursive IDM read
// are borrowed; the native queue mutation/scheduling implementation is reused.
struct PostTransaction {
  std::unique_lock<shared_mutex> context;
  std::shared_lock<shared_mutex> idm;
  std::unique_lock<shared_mutex> queue_lock;
  lv2_event_port* port=nullptr;
  lv2_event_queue* queue=nullptr;
  uint32_t port_id=0;
  uint64_t flags=0;
  bool committing=false,consumed=false;
  explicit PostTransaction(::rsx::thread& owner)
    :context(owner.sys_rsx_mtx,std::try_to_lock),
     idm(id_manager::g_mutex,std::defer_lock),queue_lock(){}
};
thread_local PostTransaction* posting=nullptr;
void test_capability(PostTransaction& tx) {
  const char* path=std::getenv("EMUCAP_RPCS3_VBLANK_CAPABILITY_TEST");
  static bool tested=false;
  if(!path||!*path||tested)return;
  unsigned rejected=0;
  auto wrong=[&](uint32_t port,uint64_t d1,uint64_t flags,uint64_t d3){
    uint32_t result=0;
    try { (void)send_on_locked_port(port,d1,flags,d3,result); }
    catch(const std::runtime_error&){++rejected;return;}
    throw std::runtime_error("invalid VBlank capability was accepted");
  };
  wrong(tx.port_id^1,0,tx.flags,0);
  wrong(tx.port_id,1,tx.flags,0);
  wrong(tx.port_id,0,tx.flags^1,0);
  wrong(tx.port_id,0,tx.flags,1);
  tx.consumed=true;wrong(tx.port_id,0,tx.flags,0);tx.consumed=false;
  tx.committing=true;
  const bool correct_lock=borrow_queue_mutex(tx.queue);
  const bool wrong_queue=borrow_queue_mutex(nullptr);
  tx.committing=false;
  if(rejected!=5||!correct_lock||wrong_queue)
    throw std::runtime_error("VBlank native capability isolation test failed");
  // All probes above precede the actual post and make no Native guest mutation.
  tested=true;
}
void test_released_capability() {
  const char* path=std::getenv("EMUCAP_RPCS3_VBLANK_CAPABILITY_TEST");
  static bool tested=false;
  if(!path||!*path||tested)return;
  // This probe runs after post_checked's stack capability and ALL native locks
  // have been released. Never wait/join another host worker while holding them.
  uint32_t result=0;
  if(posting||borrow_queue_mutex(nullptr)||send_on_locked_port(0,0,0,0,result))
    throw std::runtime_error("stale VBlank capability survived the native post");
  bool foreign_lock=true,foreign_send=true;
  std::thread foreign([&]{
    uint32_t other=0;
    foreign_lock=borrow_queue_mutex(nullptr);
    foreign_send=send_on_locked_port(0,0,0,0,other);
  });
  foreign.join();
  if(foreign_lock||foreign_send)throw std::runtime_error("foreign VBlank capability accepted");
  std::ofstream out(path);
  out<<"{\"invalid_sends_rejected\":5,\"actual_owned_lock\":true,\"wrong_queue_rejected\":true,\"foreign_thread_rejected\":true,\"stale_capability_rejected\":true,\"actual_duplicate_send_rejected\":true}\n";
  tested=true;
}
void rejection_receipt(::rsx::thread* owner,uint64_t deadline,const std::string& reason,
                       const lv2_event_queue* queue,bool context_held) {
  std::fprintf(stderr,"[emucap-native-vblank] unsupported before post: %s\n",reason.c_str());
  const char* path=std::getenv("EMUCAP_RPCS3_VBLANK_REJECTION");
  if(!path||!*path)return;
  const std::string temporary=std::string(path)+".tmp";
  std::ofstream out(temporary);
  out<<"{\"rejected_before_post\":true,\"deadline\":"<<deadline
     <<",\"reason\":\""<<reason<<"\""
     <<",\"native_count\":"<<owner->vblank_count.load()
     <<",\"queue_size\":"<<(queue?queue->events.size():0)
     <<",\"capacity\":"<<(queue?unsigned(queue->size):0);
  if(context_held&&owner->driver_info&&vm::check_addr(owner->driver_info,vm::page_readable,sizeof(RsxDriverInfo)))
    out<<",\"driver_count\":"<<+vm::_ref<RsxDriverInfo>(owner->driver_info).head[1].vBlankCount;
  out<<"}\n";
  out.close();
  if(out)std::rename(temporary.c_str(),path);
}
bool post_checked(::rsx::thread* owner,uint64_t deadline,
                  const std::function<void(uint64_t)>& post,std::string& error) {
  if(owner->isHLE)return native_hle_commands::post(*owner,deadline/80,post,error);
  PostTransaction tx(*owner);
  auto reject=[&](const char* reason){error=reason;rejection_receipt(owner,deadline,error,tx.queue,tx.context.owns_lock());return false;};
  if(!tx.context.owns_lock())return reject("context writer is active");
  if(posting||get_current_cpu_thread()||::rsx::get_current_renderer()!=owner||
     !owner->rsx_thread_running||!owner->dma_address||!owner->driver_info)
    return reject("renderer/context/auxiliary identity is not retained");
  // Raw context flags are written by context creation/free (sys_rsx_mtx), or
  // guest PPU/HLE instructions. The physical Core delegate excludes the latter
  // until this post returns. HLE's independent command FIFO is not admitted.
  if(owner->isHLE)return reject("HLE VBlank command target is not modeled");
  if(!vm::check_addr(owner->driver_info,vm::page_writable,sizeof(RsxDriverInfo)))
    return reject("driver mapping is unavailable");
  if(!tx.idm.try_lock())return reject("IDM lifecycle writer is active");
  auto& driver=vm::_ref<RsxDriverInfo>(owner->driver_info);
  tx.port_id=owner->rsx_event_port;
  tx.port=idm::check_unlocked<lv2_obj,lv2_event_port>(tx.port_id);
  if(!tx.port)return reject("raw event port typed IDM identity is absent");
  // Ports use idm::make directly, not lv2_obj::create/on_id_create: their
  // inherited exists field stays zero. The actual Native send validates the
  // typed port ID and the QUEUE exists field. Do not invent a port predicate.
  if(tx.port->type!=SYS_EVENT_PORT_LOCAL)return reject("raw event port type is unsupported");
  if(tx.port->is_busy)return reject("raw event port has a pending Native sender");
  if(!tx.port->queue)return reject("raw event port is disconnected");
  tx.queue=tx.port->queue.get();
  tx.queue_lock=std::unique_lock<shared_mutex>(tx.queue->mutex,std::try_to_lock);
  if(!tx.queue_lock.owns_lock()) { tx.queue=nullptr;return reject("event queue writer is active"); }
  if(!tx.queue->exists||tx.queue->id!=+driver.handler_queue||tx.queue->type!=SYS_PPU_QUEUE||
     (tx.queue->protocol!=SYS_SYNC_FIFO&&tx.queue->protocol!=SYS_SYNC_PRIORITY)||tx.queue->sq)
    return reject("raw event queue identity/type/waiters are unsupported");
  // Pin and identify every PPU waiter before following its intrusive links;
  // reject any SPU actor, whose instruction writes are not Core-owned yet.
  std::map<const cpu_thread*,const ppu_thread*> ppus;
  if(g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
    idm::select<named_thread<ppu_thread>>([&](u32,ppu_thread& ppu){ppus.emplace(&ppu,&ppu);},idm::unlocked);
  bool has_spu=false;
  if(g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())
    idm::select<named_thread<spu_thread>>([&](u32,spu_thread&){has_spu=true;},idm::unlocked);
  if(has_spu)return reject("SPU writers are outside this raw VBlank transaction profile");
  std::set<const cpu_thread*> seen;
  for(cpu_thread* waiter=tx.queue->pq;waiter;waiter=waiter->get_next_cpu()) {
    const auto known=ppus.find(waiter);
    if(known==ppus.end()||!seen.insert(waiter).second)
      return reject("event queue has an unpinned/cyclic PPU waiter");
    if(known->second->state & (cpu_flag::again+cpu_flag::exit+cpu_flag::req_exit+cpu_flag::stop))
      return reject("event queue waiter cannot accept a native delivery");
  }
  tx.flags=(SYS_RSX_EVENT_VBLANK|(owner->enable_second_vhandler?SYS_RSX_EVENT_SECOND_VBLANK_BASE<<1:0))&
           (+driver.handlers|(0xffff'ffffull<<32));
  if(tx.flags&&!tx.queue->pq&&tx.queue->events.size()>=tx.queue->size)
    return reject("raw VBlank event queue is full");
  struct Reset {~Reset(){posting=nullptr;}} reset;
  posting=&tx;
  test_capability(tx);
  post(deadline/80);
  if(tx.consumed!=(tx.flags!=0)) {error="native VBlank did not consume its exact locked send";return false;}
  if(tx.flags&&std::getenv("EMUCAP_RPCS3_VBLANK_CAPABILITY_TEST")) {
    uint32_t result=0;bool rejected=false;
    try{(void)send_on_locked_port(tx.port_id,0,tx.flags,0,result);}
    catch(const std::runtime_error&){rejected=true;}
    if(!rejected)throw std::runtime_error("actual VBlank send budget was reused");
  }
  error.clear();return true;
}
std::mutex mutex;
std::condition_variable cv;
::rsx::thread* worker_owner=nullptr;
std::shared_ptr<Task> task;
bool observed=false,finished=false,cancelled=false,configured=false,used=false;
uint64_t start_tick=0,base_tick=0,rate=0,period_ticks=0,count=0,total=0,next_tick=0;
bool stopped(::rsx::thread* owner) {
  return cancelled || owner->is_stopped() || !owner->rsx_thread_running || thread_ctrl::state()==thread_state::aborting;
}
bool configure_rate(std::string& error) {
  rate=g_cfg.video.vblank_rate;
  period_ticks=(1'000'000+uint64_t{g_cfg.video.vblank_ntsc.get()}*1000)*80;
  if(!rate||rate>period_ticks){error="unsupported native VBlank rational rate";return false;}
  return true;
}
bool program_next(std::string& error) {
  const uint64_t offset=(count+1)*period_ticks/rate;
  if(offset>UINT64_MAX-base_tick){error="native VBlank logical clock overflow";return false;}
  next_tick=base_tick+offset;return true;
}
}
bool run_worker(::rsx::thread* owner,std::function<void(uint64_t)> post) {
  if(!native_scheduler::enabled())return false;
  ThreadActor actor(emucap_rpcs3_pause_coordinator(),true);
  {
    std::lock_guard lock(mutex);worker_owner=owner;observed=true;finished=false;
  }
  cv.notify_all();
  if(actor)for(;;){
    SafeWait wait;
    if(!wait)break;
    {
      std::unique_lock lock(mutex);
      // This host poll only observes native stop/cancel or mailbox work. It
      // never advances the emulated clock or manufactures a guest deadline.
      cv.wait_for(lock,std::chrono::milliseconds(1),[&]{return stopped(owner)||task!=nullptr;});
    }
    // Release the actual host lock and acknowledge the actor BEFORE consuming
    // any request, cancellation result or stop signal.
    if(!wait.finish())break;
    std::shared_ptr<Task> work;
    {
      std::lock_guard lock(mutex);
      if(stopped(owner))break;
      if(!task)continue;
      work=task;work->started=true;
    }
    bool ok=work->enter();
    if(ok){
      try{ok=post_checked(owner,work->deadline,post,work->error);if(ok)test_released_capability();}
      catch(const std::exception& e){work->error=e.what();ok=false;}
      catch(...){work->error="native VBlank post threw";ok=false;}
      const bool returned=work->leave();ok=ok&&returned;
    }
    {
      std::lock_guard lock(mutex);work->ok=ok;work->done=true;
      if(task==work)task.reset();
    }
    cv.notify_all();
  }
  {
    std::lock_guard lock(mutex);finished=true;
    if(task&&!task->started){task->done=true;task->ok=false;task.reset();}
  }
  cv.notify_all();return true;
}
template<class NativeCpu> static bool synchronize_source(NativeCpu& source,uint64_t now,std::optional<uint64_t>& deadline,std::string& error) {
  auto* owner=::rsx::get_current_renderer();
  if(!owner){error="native VBlank renderer unavailable";return false;}
  if(!owner->rsx_thread_running){
    std::lock_guard lock(mutex);configured=false;deadline.reset();error.clear();return true;
  }
  {
    std::lock_guard lock(mutex);
    if(configured){deadline=next_tick;return true;}
    if(used){error="multiple native RSX contexts are outside the current logical VBlank profile";return false;}
  }
  // The first instruction after context-creation HLE is outside all creator/
  // IDM/sys_rsx locks. Keep its logical tick fixed while native startup arrives.
  lv2_obj::prepare_for_sleep(source);
  SafeWait wait;
  if(!wait){error="native VBlank startup cancelled";return false;}
  {
    std::unique_lock lock(mutex);
    cv.wait(lock,[&]{return cancelled||(observed&&worker_owner==owner);});
  }
  if(!wait.finish()){error="native VBlank startup cancelled";return false;}
  {
    std::lock_guard lock(mutex);
    if(cancelled||finished){error="native VBlank worker terminated during startup";return false;}
    start_tick=base_tick=now;count=total=0;
    if(!configure_rate(error)||!program_next(error))return false;
    used=configured=true;deadline=next_tick;
  }
  if(source.check_state()){error="native VBlank startup source stopped";return false;}
  error.clear();return true;
}
template<class NativeCpu> static bool deliver_source(NativeCpu& source,uint64_t deadline,const std::function<bool()>& enter,
             const std::function<bool()>& leave,std::string& error) {
  auto work=std::make_shared<Task>();work->source=source.id;work->deadline=deadline;work->enter=enter;work->leave=leave;
  lv2_obj::prepare_for_sleep(source);
  SafeWait wait;
  if(!wait){error="native VBlank source cancelled";return false;}
  {
    std::unique_lock lock(mutex);
    if(cancelled||finished||!configured||deadline!=next_tick||task){error="native VBlank mailbox/clock mismatch";return false;}
    task=work;cv.notify_all();
    // Even after cancellation retain native renderer/closure ownership until
    // the actual worker returns. cancel() only completes never-started work.
    cv.wait(lock,[&]{return work->done;});
  }
  if(!wait.finish()||!work->ok){error=work->error.empty()?"native VBlank delivery cancelled or owner rejected its lease":work->error;return false;}
  error.clear();return true;
}
bool borrow_queue_mutex(const lv2_event_queue* queue) {
  return posting&&posting->committing&&posting->queue==queue&&posting->context.owns_lock()&&
         posting->idm.owns_lock()&&posting->queue_lock.owns_lock();
}
bool send_on_locked_port(uint32_t port,uint64_t data1,uint64_t flags,uint64_t data3,uint32_t& result) {
  if(!posting)return false;
  auto& tx=*posting;
  if(!tx.context.owns_lock()||!tx.idm.owns_lock()||!tx.queue_lock.owns_lock()||
     port!=tx.port_id||data1!=0||data3!=0||flags!=tx.flags||tx.consumed||tx.committing||
     tx.port->queue.get()!=tx.queue||!tx.queue->exists)
    throw std::runtime_error("VBlank send does not match its unique native lock capability");
  const u64 source=tx.port->name?tx.port->name:(u64{process_getpid()+0u}<<32)|port;
  lv2_obj::notify_all_t notify;
  tx.committing=true;
  const auto error=tx.queue->send(source,data1,flags,data3);
  tx.committing=false;
  result=+error;
  ensure(result==CELL_OK);
  tx.consumed=true;
  return true;
}
bool advance(uint64_t delivered,std::string& error) {
  std::lock_guard lock(mutex);
  if(!configured||delivered!=next_tick){error="native VBlank completion did not match programmed event";return false;}
  ++count;++total;
  if(count==rate){
    if(period_ticks>UINT64_MAX-base_tick){error="native VBlank cycle clock overflow";return false;}
    base_tick+=period_ticks;count=0;if(!configure_rate(error))return false;
  }
  return program_next(error);
}
std::vector<std::pair<std::string,uint64_t>> semantic_words() {
  std::lock_guard lock(mutex);
  std::vector<std::pair<std::string,uint64_t>> words{{"vblank.schema",1},{"vblank.active",configured},
    {"vblank.used",used},{"vblank.start_tick",start_tick},{"vblank.base_tick",base_tick},
    {"vblank.rate",rate},{"vblank.period_ticks",period_ticks},{"vblank.cycle_count",count},
    {"vblank.total",total},{"vblank.next_tick",next_tick},{"vblank.pending",task!=nullptr}};
  if(task){words.emplace_back("vblank.pending.source",task->source);words.emplace_back("vblank.pending.deadline",task->deadline);}
  return words;
}
void cancel() {
  std::lock_guard lock(mutex);cancelled=true;
  if(task&&!task->started){task->done=true;task->ok=false;task.reset();}
  cv.notify_all();
}
bool synchronize(ppu_thread& source,uint64_t now,std::optional<uint64_t>& deadline,std::string& error) {
 return synchronize_source(source,now,deadline,error);
}
bool synchronize(cpu_thread& source,uint64_t now,std::optional<uint64_t>& deadline,std::string& error) {
 return native_cpu_source::valid(source,error)&&synchronize_source(source,now,deadline,error);
}
bool deliver(ppu_thread& source,uint64_t deadline,const std::function<bool()>& enter,const std::function<bool()>& leave,std::string& error) {
 return deliver_source(source,deadline,enter,leave,error);
}
bool deliver(cpu_thread& source,uint64_t deadline,const std::function<bool()>& enter,const std::function<bool()>& leave,std::string& error) {
 return native_cpu_source::valid(source,error)&&deliver_source(source,deadline,enter,leave,error);
}

}
