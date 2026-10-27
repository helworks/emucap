// Development PPU -> actual RSX owner delegation; no host-clock permissions.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
class ppu_thread;
namespace rsx { class thread; namespace FIFO { class FIFO_control; } }
namespace emucap_rpcs3::native_scheduler {
bool physical_owner(uint64_t source);
struct CoreTurn {uint64_t source,domain,event_id,deadline,tick,sequence;};
bool read_actual_delegate(CoreTurn&);
bool can_reacquire(ppu_thread&);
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
bool capture(uint64_t generation,const std::function<bool()>& frozen,
             std::vector<std::pair<std::string,uint64_t>>&,std::string&);
std::vector<std::pair<std::string,uint64_t>> semantic_words();
void cancel();
}
