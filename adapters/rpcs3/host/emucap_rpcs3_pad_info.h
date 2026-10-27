// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
struct pad_info;
namespace emucap_rpcs3::pad_info_state {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  bool fxo_pad_input_lifetimes_pinned=false;
};
// Independent actual pad-thread / Pad backing / sys_config service and logical
// input-event state must already be completely captured or explicitly excluded
// by the enforced profile. Keep all producer, callback and teardown exclusions
// and native lifetimes until capture returns. Unknown/default rejects, even for
// absence; this metadata object does not contain button samples or event queues.
using VerifyDependencies=std::function<bool(std::uint64_t,std::string&)>;
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
// Caller pins this exact initialized native object from a complete native FXO
// census. nullptr means actual absence, never an unobserved/dropped object.
// Takes a genuine shared try-lock on pad::g_pad_mutex; never polls input,
// clears ASSIGN_CHANGES, invokes sys_io_serialize or clamps max_connect.
bool capture(const ::pad_info*,const FrozenBoundary&,const VerifyDependencies&,State&,std::string&);
}
