// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace emucap_rpcs3::sysutil {
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct Dispatcher {std::uint32_t event_code=0,function=0;};
struct Callback {std::uint32_t function=0,user_data=0;};
struct View {
  bool present=false,registered_pending=false,draw_started=false;
  std::uint64_t callback_id_assigner=0,read_counter=0,active_dispatch_calls=0;
  std::array<Dispatcher,32> dispatchers{};
  std::array<Callback,4> callbacks{};
  std::vector<bool> abort_queues;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
// A native CheckCallback frame can own a popped FIFO and a running closure.
// Such frames cannot be represented by observing the manager's now-empty queue.
class DispatchCall {
public:
  DispatchCall();~DispatchCall();
  DispatchCall(const DispatchCall&)=delete;
  DispatchCall& operator=(const DispatchCall&)=delete;
};
std::uint64_t active_dispatches();
bool valid_boundary(const FrozenBoundary&,std::string&);
bool project(const View&,const FrozenBoundary&,State&,std::string&);
// Defined in the actual cellSysutil TU overlay. Pin FXO and every auxiliary
// writer, including UI/network/termination sources, through this frozen lease.
// Queue observers only: no pop, callback, Native save, service or allocation.
bool capture(const FrozenBoundary&,State&,std::string&);
}
