// Experimental controller operations executed by the scheduled native CPU.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "boundary_queue.h"
#include <functional>
class ppu_thread;
namespace rsx { class thread; }
namespace emucap_rpcs3::native_boundary {
struct Frozen {
  BoundaryQueue::Position position;
  uint64_t generation;
  ::rsx::thread* renderer;
  bool retain_until_resume = false;
  bool valid() const;
};
using Action = std::function<bool(Frozen&, std::string&)>;
std::shared_ptr<BoundaryQueue::Ticket> enqueue(Action);
// Only call outside native locks, while the current PPU owns the logical core.
bool poll(ppu_thread&);
// A committed HLE wait has already withdrawn native CPU/VM ownership. Resume
// its pending logical transaction without check_state() waiting on the very
// event that this transaction still has to deliver.
bool poll_wait(ppu_thread&);
bool visit(ppu_thread&, Action, std::string& error);
bool visit_wait(ppu_thread&, Action, std::string& error);
void retain(Frozen&);
bool retained();
void cancel();
}
