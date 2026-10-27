// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace rsx { class thread; namespace FIFO { class FIFO_control; } }
namespace emucap_rpcs3::fifo_state {
struct ActualStamp {
  std::uint64_t epoch=0,source=0,domain=0,event_id=0,event_deadline=0,tick=0,sequence=0;
  bool active_delegate=false,packet_boundary=false;
  bool operator==(const ActualStamp&) const=default;
};
// TRUSTED pure native query, independent of the producer verifier below.
// Must inspect actual Core ownership, bound delegate/event/source/host thread,
// epoch and audited native packet phase. No callback/service/mutation. Unknown
// is false. Provider code and actual native/Core lifetimes remain pinned.
using ActualTurnReader=bool(*)(const ::rsx::thread&,const ::rsx::FIFO::FIFO_control&,
                             ActualStamp&,std::string&) noexcept;
// Startup registration stores only the function pointer, never invokes it or
// touches native FXO. Same pointer is idempotent; null or a different binding
// poisons registration permanently. Missing/poisoned is unsupported.
void register_actual_turn_reader(ActualTurnReader);
using VerifyOwnerTurn=std::function<bool(const ::rsx::thread&,
  const ::rsx::FIFO::FIFO_control&,std::uint64_t,std::string&)>;
struct Boundary {
  std::uint64_t turn_epoch=0;
  // Required, UNKNOWN by default. Retain all producer/CPU/VM/IO-map/FXO/FIFO
  // lifetimes and writer exclusions through return; verify the audited packet
  // boundary/Core turn. Mid-fetch or a partly filled cache is NEVER safe.
  // This callback cannot certify actual ownership: the independent trusted
  // reader must match the complete initial stamp before AND after each call.
  VerifyOwnerTurn verify_owner_turn;
};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
// Current native RSX owner only: actual renderer/current CPU and FIFO/ctrl/IO
// table identities must agree. Active Core turn, NOT paused-CPU generation.
// Three dependency verifications (before read, after read, FINAL), each with
// trusted full-stamp + direct identity checks before/after, including FINAL's
// post-query. Any failure leaves output intact; error nonempty. Success clears
// error. No native service, constructor, serializer, read_put or guest read.
// m_args_ptr is actual u32 guest address, retained exactly. Cache hashes only
// its fully defined [0,size) prefix, never uninitialized tail/padding. Guest
// RAM, mapping contents and the rest of RSX are separate required domains.
// Under -fno-exceptions, verifier must return false rather than throw.
bool capture(const ::rsx::thread&,const Boundary&,State&,std::string&);
struct NativeAccess; // Friend-only reader; no native field/layout changes.
} // namespace emucap_rpcs3::fifo_state
