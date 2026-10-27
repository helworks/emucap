// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_ipc.h"
#include "Emu/IPC.h"
#include "Emu/Cell/lv2/sys_cond.h"
#include "Emu/Cell/lv2/sys_event_flag.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "Emu/Cell/lv2/sys_mutex.h"
#include "Emu/Cell/lv2/sys_rwlock.h"
#include "Emu/Cell/lv2/sys_semaphore.h"
#include "Emu/IdManager.h"
#include <algorithm>
#include <map>
namespace emucap_rpcs3::native_ipc {
namespace {
template<class T>
bool family(const std::string& name, const std::map<const lv2_obj*, uint32_t>& refs,
            native_lv2::Words& words, std::string& error) {
  const auto prefix = "ipc." + name + ".";
  const bool present = g_fxo->is_init<ipc_manager<T, u64>>();
  words.emplace_back(prefix + "present", present);
  if (!present) return true;
  const auto& manager = g_fxo->get<ipc_manager<T, u64>>();
  std::vector<std::pair<uint64_t, uint32_t>> entries;
  const bool visited = manager.emucap_observe([&](u64 key, const T* object) {
    uint32_t id = 0;
    if (object) {
      const auto found = refs.find(static_cast<const lv2_obj*>(object));
      if (found == refs.end()) { error = "IPC object has no pinned guest-ID identity: " + name; return false; }
      id = found->second;
    }
    entries.emplace_back(key, id); return true;
  });
  if (!visited) { if (error.empty()) error = "IPC manager has a live writer: " + name; return false; }
  std::sort(entries.begin(), entries.end());
  words.emplace_back(prefix + "count", entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto entry = prefix + "entry." + std::to_string(i) + ".";
    words.emplace_back(entry + "key", entries[i].first);
    words.emplace_back(entry + "object_id", entries[i].second);
  }
  return true;
}
}
bool capture(native_lv2::Words& output, std::string& error) {
  std::map<const lv2_obj*, uint32_t> refs;
  if (g_fxo->is_init<id_manager::id_map<lv2_obj>>()) {
    idm::select<lv2_obj>([&](u32 id, lv2_obj& object) {
      const auto found = refs.emplace(&object, id);
      if (!found.second) found.first->second = std::min(found.first->second, id);
    }, idm::unlocked);
  }
  native_lv2::Words words;
  if (!family<lv2_cond>("cond", refs, words, error) ||
      !family<lv2_event_flag>("event_flag", refs, words, error) ||
      !family<lv2_event_queue>("event_queue", refs, words, error) ||
      !family<lv2_memory>("memory", refs, words, error) ||
      !family<lv2_mutex>("mutex", refs, words, error) ||
      !family<lv2_rwlock>("rwlock", refs, words, error) ||
      !family<lv2_sema>("semaphore", refs, words, error)) return false;
  output = std::move(words); error.clear(); return true;
}
}
