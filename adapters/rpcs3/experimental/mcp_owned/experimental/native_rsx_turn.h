// Development PPU -> actual RSX owner delegation; no host-clock permissions.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <memory>
#include "native_scheduler.h"
#include "native_fxo_lifetime.h"
#include <string>
#include <utility>
#include <vector>
class ppu_thread;
class cpu_thread;
namespace rsx { class thread; namespace FIFO { class FIFO_control; } }
namespace emucap_rpcs3::native_scheduler {
bool physical_owner(uint64_t source);
struct CoreTurn {uint64_t source,domain,event_id,deadline,tick,sequence;};
bool read_actual_delegate(CoreTurn&);
bool can_reacquire(ppu_thread&);
bool can_reacquire(cpu_thread&);
}
namespace emucap_rpcs3::native_rsx_turn {
enum class Stop : uint64_t { none, idle, quantum, waiting_label, waiting_arguments,
  self_jump, bootstrap, cancelled, unsupported };
bool enabled();
// Actor creator/init is separate from Guest work. Called by the actual owner
// after backend init, before startup local tasks or FIFO mutation.
bool bootstrap_gate(::rsx::thread&);
// Actual outer C++ frame: settle started work only AFTER the native on_task
// frame returns/unwinds, including bootstrap returns before run_owner.
void owner_frame(::rsx::thread&,std::function<void()> native_body);
// True replaces the native loop. Callback executes ONE original iteration on
// that same native owner, only while its actual Core delegate is entered.
bool run_owner(::rsx::thread&,std::function<bool()> iteration);
void command(::rsx::thread&,uint32_t command);
// Actual FIFO fill seams bracket publication of cache size and completion of
// every advertised byte. An aborted fill never becomes an observable boundary.
void cache_fill_begin(const ::rsx::FIFO::FIFO_control&);
void cache_fill_complete(const ::rsx::FIFO::FIFO_control&);
// First packet-only profile rejects an unresolved label BEFORE native host
// recovery timers/spins. A later profile must model actual PPU handback.
void require_label(::rsx::thread&,uint32_t address,uint32_t expected);
// Source PPU owns Core and has returned from HLE/creator locks. Optional epoch
// becomes a domain3/id=epoch event due at this exact logical tick.
bool prepare(ppu_thread&,std::optional<uint64_t>& epoch,std::string&);
bool deliver(ppu_thread&,uint64_t epoch,uint64_t deadline,
             const std::function<bool()>& enter,const std::function<bool()>& leave,std::string&);
bool prepare(cpu_thread&,std::optional<uint64_t>&,std::string&);
bool deliver(cpu_thread&,uint64_t,uint64_t,const std::function<bool()>&,const std::function<bool()>&,std::string&);
bool capture(uint64_t generation,const std::function<bool()>& frozen,
             std::vector<std::pair<std::string,uint64_t>>&,std::string&);
std::vector<std::pair<std::string,uint64_t>> semantic_words();
// EXTERNAL PROTOTYPE: borrowed Reader must remain local/alive through release.
// Neither prepare nor a Ticket is ACK authority. InitialReady without the
// enrolled physical controller is explicitly unsupported.
class PauseTicket {
  struct Impl;std::shared_ptr<Impl> impl_;
  friend class ParkedPauseLease;
  friend bool try_join_parked_pause(const PauseTicket&,const native_fxo_lifetime::Reader&,class ParkedPauseLease&,std::string&);
public:PauseTicket()=default;
};
class ParkedPauseLease {
  struct Impl;std::unique_ptr<Impl> impl_;
  friend bool try_prepare_parked_pause(const native_fxo_lifetime::Reader&,::rsx::thread&,uint64_t,native_scheduler::Checkpoint,ParkedPauseLease&,std::string&);
  friend bool try_join_parked_pause(const PauseTicket&,const native_fxo_lifetime::Reader&,ParkedPauseLease&,std::string&);
public:
  ParkedPauseLease();~ParkedPauseLease();
  ParkedPauseLease(ParkedPauseLease&&)noexcept;ParkedPauseLease& operator=(ParkedPauseLease&&)noexcept;
  ParkedPauseLease(const ParkedPauseLease&)=delete;ParkedPauseLease& operator=(const ParkedPauseLease&)=delete;
  bool take_renderer_hold(std::string&);
  bool await_ack(std::string&); // WAIT ONLY, after ALL consumer locks released.
  bool check(std::string&);
  bool ticket(PauseTicket&,std::string&);
  bool unpause(std::string&);
  bool release(std::string&); // owner thread only, after unpause, before Reader.
};
bool try_prepare_parked_pause(const native_fxo_lifetime::Reader&,::rsx::thread&,uint64_t,
    native_scheduler::Checkpoint,ParkedPauseLease&,std::string&);
bool try_join_parked_pause(const PauseTicket&,const native_fxo_lifetime::Reader&,
    ParkedPauseLease&,std::string&);
// Distinct actual post-backend/pre-GCM owner frame; NEVER a Running grant.
class BootstrapPauseTicket {
  struct Impl;std::shared_ptr<Impl> impl_;
  friend class BootstrapPauseLease;
  friend bool try_join_bootstrap_pause(const BootstrapPauseTicket&,const native_fxo_lifetime::Reader&,class BootstrapPauseLease&,std::string&);
public:BootstrapPauseTicket()=default;
};
class BootstrapPauseLease {
  struct Impl;std::unique_ptr<Impl> impl_;
  friend bool try_prepare_bootstrap_pause(const native_fxo_lifetime::Reader&,::rsx::thread&,uint64_t,native_scheduler::Checkpoint,BootstrapPauseLease&,std::string&);
  friend bool try_join_bootstrap_pause(const BootstrapPauseTicket&,const native_fxo_lifetime::Reader&,BootstrapPauseLease&,std::string&);
public:
  BootstrapPauseLease();~BootstrapPauseLease();
  BootstrapPauseLease(BootstrapPauseLease&&)noexcept;BootstrapPauseLease& operator=(BootstrapPauseLease&&)noexcept;
  BootstrapPauseLease(const BootstrapPauseLease&)=delete;BootstrapPauseLease& operator=(const BootstrapPauseLease&)=delete;
  bool take_renderer_hold(std::string&);
  bool await_ack(std::string&); // WAIT ONLY: no Native/MCP/IDM locks retained.
  bool check(std::string&);
  bool ticket(BootstrapPauseTicket&,std::string&);
  bool unpause(std::string&);
  bool release(std::string&); // owning thread, after unpause.
};
bool try_prepare_bootstrap_pause(const native_fxo_lifetime::Reader&,::rsx::thread&,uint64_t,
    native_scheduler::Checkpoint,BootstrapPauseLease&,std::string&);
bool try_join_bootstrap_pause(const BootstrapPauseTicket&,const native_fxo_lifetime::Reader&,
    BootstrapPauseLease&,std::string&);
// Actual provider reservation, not an input boolean. Work paths also recheck
// BOTH gates under the SAME mailbox mutex before publishing any pending Task.
bool bootstrap_pause_admission_blocked();
void cancel();
}
