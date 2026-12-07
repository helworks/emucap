// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
class ppu_thread;
class cpu_thread;
struct lv2_event_queue;
namespace rsx {class thread;}
namespace emucap_rpcs3::native_vblank {
// FIRST actual native thread entry, after creator locks. True replaces its
// host clock loop with a mailbox of logical events, delivered on this worker.
bool run_worker(::rsx::thread*,std::function<void(uint64_t)> post);
bool synchronize(ppu_thread&,uint64_t now,std::optional<uint64_t>& deadline,std::string&);
bool deliver(ppu_thread&,uint64_t deadline,const std::function<bool()>& enter,
             const std::function<bool()>& leave,std::string&);
bool synchronize(cpu_thread&,uint64_t,std::optional<uint64_t>&,std::string&);
bool deliver(cpu_thread&,uint64_t,const std::function<bool()>&,const std::function<bool()>&,std::string&);
bool advance(uint64_t delivered,std::string&);
// These hooks borrow actual locks held by this worker's private transaction.
// Callers cannot assert exclusion or supply a queue/port capability themselves.
bool borrow_queue_mutex(const lv2_event_queue*);
bool send_on_locked_port(uint32_t port,uint64_t data1,uint64_t flags,uint64_t data3,uint32_t& result);
std::vector<std::pair<std::string,uint64_t>> semantic_words();
void cancel();
}
