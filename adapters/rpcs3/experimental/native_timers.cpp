// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_timers.h"
#include "native_scheduler.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include "Emu/Cell/lv2/sys_timer.h"
#include "Emu/IdManager.h"
#include <atomic>
#include <shared_mutex>
namespace emucap_rpcs3::native_timers {
namespace {std::atomic<bool> observed{false};}
bool worker_observed() {return observed.load(std::memory_order_acquire);}
bool run_worker() {
  if (!native_scheduler::enabled()) return false;
  ThreadActor actor(emucap_rpcs3_pause_coordinator(), true);
  if (!actor) return true;
  observed.store(true, std::memory_order_release);
  (void)ThreadActor::checkpoint();
  return true;
}
bool collect(std::vector<Deadline>& output, std::string& error) {
  std::vector<Deadline> deadlines;
  bool valid = true;
  if (g_fxo->is_init<id_manager::id_map<lv2_obj>>()) {
    reader_lock lifetimes(id_manager::g_mutex);
    const auto& map = g_fxo->get<id_manager::id_map<lv2_obj>>();
    if (map.highest_index > map.vec_keys.size()) {error = "native timer IDM cursor exceeds capacity"; return false;}
    // allocate_id publishes highest_index=index+1. Entries beyond that cursor
    // have never existed; avoid scanning all8192 reserved slots per PPC op.
    for (size_t index = 0; index < map.highest_index; ++index) {
      if (map.vec_keys[index].type() != id_manager::typeinfo::get_type<lv2_timer>()) continue;
      auto* base = map.vec_data[index].observe();
      if (!base) continue;
      auto& timer = *static_cast<lv2_timer*>(base);
      const auto id = map.vec_keys[index].value();
      std::shared_lock lock(timer.mutex, std::try_to_lock);
      if (!lock) {error = "native timer writer escaped logical owner"; valid = false; break;}
      const auto state = timer.state.load();
      if (state == SYS_TIMER_STATE_STOP) continue;
      if (state != SYS_TIMER_STATE_RUN || timer.expire.load() > (UINT64_MAX - 1) / 80) {
        error = "native timer has unsupported lifecycle or logical deadline overflow"; valid = false; break;
      }
      deadlines.push_back({id, timer.expire.load() * 80});
    }
  }
  if (!valid) return false;
  std::sort(deadlines.begin(), deadlines.end(), [](const auto& a, const auto& b) {return a.id < b.id;});
  output = std::move(deadlines); error.clear(); return true;
}
bool deliver(uint32_t id, uint64_t now, std::string& error) {
  const auto timer = idm::get<lv2_obj, lv2_timer>(id, [](lv2_timer&) {});
  if (!timer) {error = "logical timer delivery references a retired native timer"; return false;}
  // Uses the actual locked native queue/period transition. No timer/IDM lock is
  // held by this caller while send()/notify_all() wakes the native waiters.
  (void)timer->check(now);
  error.clear(); return true;
}
}
