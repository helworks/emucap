// Private Native sys_io continuation hooks; no active Root/builder wiring.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_NATIVE_SYSIO_CONTINUATION_V1_H
#define EMUCAP_RPCS3_NATIVE_SYSIO_CONTINUATION_V1_H
#include "emucap_rpcs3_sysio_continuation.h"
#include "Emu/IdManager.h"
#include "Emu/Cell/lv2/sys_event.h"
#include <memory>
#include <utility>
class ppu_thread;
namespace emucap_rpcs3::native_root {template<class Reader,class IdmLock> class IdentityCut;}
namespace emucap_rpcs3::native_fxo_lifetime {class Reader;}
namespace emucap_rpcs3::observe {struct Partial;}
namespace emucap_rpcs3::sysio_native {
bool enabled();
void bind(ppu_thread& source,std::uint32_t receiver,std::uint32_t queue);
// Scoped selection around the existing LLE creation call. No Native lock or
// Core ownership is retained across guest execution. Actual syscall hooks
// revalidate physical authority before binding and before the first start.
class CreationFrame {
  struct State;std::unique_ptr<State> state_;
  static thread_local State* active_;
  friend void after_ppu_create(ppu_thread&,std::uint32_t);
  friend void before_ppu_start(ppu_thread&,std::uint32_t);
public:
  CreationFrame(ppu_thread&,std::uint32_t queue);
  ~CreationFrame();
  CreationFrame(const CreationFrame&)=delete;
  CreationFrame& operator=(const CreationFrame&)=delete;
  void finish(std::uint32_t receiver);
};
void after_ppu_create(ppu_thread&,std::uint32_t receiver);
void before_ppu_start(ppu_thread&,std::uint32_t receiver);
void arm(ppu_thread&,std::uint32_t queue);
error_code receive(ppu_thread&,std::uint32_t queue);
void delay(ppu_thread&,std::uint64_t usec,bool retry);
bool notify(ppu_thread&,std::uint64_t port,std::uint64_t state);
void skip_notify(ppu_thread&);
void finish(ppu_thread&);
void stopping(ppu_thread&,std::uint32_t receiver,std::uint32_t queue);

// Actual source authority is PRIVATE in the .cpp: a physical Core PPU owner,
// matching Native current CPU, retained FXO Reader and real same-frame IDM
// read lock. There is no bool/TLS registration API for foreign producers.
class QueueEffects {
  struct Impl;std::unique_ptr<Impl> impl_;
public:
  QueueEffects(lv2_event_queue&,sysio_continuation::Event); // send, before ALL effects
  QueueEffects(ppu_thread&,std::uint32_t queue); // receive, before ALL effects
  ~QueueEffects();QueueEffects(const QueueEffects&)=delete;QueueEffects& operator=(const QueueEffects&)=delete;
  bool active()const;
  bool borrows(const lv2_event_queue*)const;
  stx::shared_ptr<lv2_event_queue> pinned_queue()const;
  void before_delivery(ppu_thread&,sysio_continuation::Event,sysio_continuation::Delivery);
  void after_delivery();
  void release_native_locks();
  // After actual queue registration/IDM/native lock scopes, before ANY wait.
  void release_before_wait();
};
template<class Function> auto receive_queue(QueueEffects& effects,u32 id,Function&& function) {
  using Result=decltype(idm::get<lv2_obj,lv2_event_queue>(id,std::forward<Function>(function)));
  if(!effects.active())return idm::get<lv2_obj,lv2_event_queue>(id,std::forward<Function>(function));
  // Re-locking IDM while retaining its read lease can deadlock a queued writer.
  // Use the SAME actual pinned reference instead; do not copy the callback.
  auto queue=effects.pinned_queue();if(!queue)return Result{};
  auto* object=queue.get();auto result=Result{std::move(queue),std::forward<Function>(function)(*object)};
  // Preserve the original lock-release order BEFORE the temporary callback's
  // notify_all_t destructor. Writer capability survives that whole expression.
  effects.release_native_locks();return result;
}

// Actual fields read only while the same native class/queue/Pad cut is held.
struct DiagnosticNative {
  bool config_present=false,queue_exists=false,spu_waiter=false;
  std::int32_t config_counter=0;
  std::uint32_t ppu=0,queue=0,ppu_waiter=0;
  std::uint64_t gpr[4]{},start=0,end=0;
  sysio_continuation::CoreActor core;
  std::vector<sysio_continuation::Event> events;
};
class CaptureLease {
  struct Impl;std::unique_ptr<Impl> impl_;
public:
  CaptureLease();~CaptureLease();CaptureLease(const CaptureLease&)=delete;CaptureLease& operator=(const CaptureLease&)=delete;
  bool check(std::string&);
  bool snapshot(sysio_continuation::Snapshot&,std::string&);
  bool diagnostic(DiagnosticNative&,std::string&);
private:
  friend bool try_capture(const native_root::IdentityCut<native_fxo_lifetime::Reader,::reader_lock>&,
      const observe::Partial&,const std::function<bool()>&,CaptureLease&,std::string&);
};
bool try_capture(const native_root::IdentityCut<native_fxo_lifetime::Reader,::reader_lock>&,
    const observe::Partial&,const std::function<bool()>& frozen,CaptureLease&,std::string&);
// Defining-TU config lock, acquired only under the caller's physical FXO cut.
struct ConfigFields {bool present=false;std::int32_t counter=0;std::uint32_t ppu=0,queue=0;};
class ConfigHold {public:virtual ~ConfigHold()=default;virtual const ConfigFields& fields()const=0;};
std::unique_ptr<ConfigHold> try_config_hold(std::string&);
}
#endif
