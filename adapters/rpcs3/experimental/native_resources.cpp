// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_resources.h"
#include "emucap_rpcs3_shared_memory.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "Emu/Memory/vm.h"
#include "Emu/IdManager.h"
#include "util/vm.hpp"
#include <algorithm>
#include <map>
#include <set>

namespace emucap_rpcs3::resources {
namespace {
struct Backing {
  uint32_t logical_id;
  const std::shared_ptr<utils::shm>* holder;
};
bool fail(std::string& error, const char* text) { error = text; return false; }
}
bool capture_shared(const std::function<bool()>& frozen, Shared& output, std::string& error) {
  if (!frozen || !frozen()) return fail(error, "shared resource capture requires frozen generation");
  Shared result;
  std::set<const lv2_memory_container*> containers;
  auto container = [&](const lv2_memory_container& native) {
    shared_memory::State state;
    if (!shared_memory::capture_container(native, state, error)) return false;
    containers.insert(&native);
    result.states.push_back({lv2_memory_container::id_base, state.guest_id, std::move(state.words)});
    return true;
  };
  if (g_fxo->is_init<lv2_memory_container>() && !container(g_fxo->get<lv2_memory_container>())) return false;
  bool ok = true;
  if (g_fxo->is_init<id_manager::id_map<lv2_memory_container>>()) {
    idm::select<lv2_memory_container>([&](u32 id, lv2_memory_container& native) {
      if (id != native.id) { error = "memory container native/IDM guest IDs disagree"; ok = false; }
      if (ok) ok = container(native);
    }, idm::unlocked);
  }
  if (!ok) return false;
  std::vector<std::pair<uint32_t, const lv2_memory*>> memories;
  if (g_fxo->is_init<id_manager::id_map<lv2_obj>>()) {
    idm::select<lv2_obj, lv2_memory>([&](u32 id, lv2_memory& native) { memories.emplace_back(id, &native); }, idm::unlocked);
  }
  std::sort(memories.begin(), memories.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::map<const utils::shm*, Backing> backings;
  for (const auto& memory : memories) {
    if (memory.second->ct && !containers.count(memory.second->ct)) return fail(error, "shared memory has an unpinned native container");
    if (const auto* holder = memory.second->shm.observe(); holder && *holder)
      backings.emplace(holder->get(), Backing{memory.first, holder});
  }
  std::map<const utils::shm*, shared_memory::BackingState> captured;
  auto reader = [&](const utils::shm& native, shared_memory::BackingState& state, std::string& e) {
    if (const auto found = captured.find(&native); found != captured.end()) { state = found->second; return true; }
    const auto found = backings.find(&native);
    if (found == backings.end() || !native.size()) return fail(e, "unknown or zero-sized shared backing");
    const uint64_t size = native.size();
    const uint8_t* source = nullptr;
    // Borrow the existing shared_ptr; this neither copies ownership nor maps.
    if (const auto address = vm::get_shm_addr(*found->second.holder); address && size <= (uint64_t{1} << 32) - address) {
      bool allocated = true;
      for (uint64_t offset = 0; offset < size; offset += 4096)
        allocated &= vm::get_addr_flags(static_cast<u32>(address + offset)).first;
      if (allocated) source = vm::g_sudo_addr + address;
    }
    if (!source) source = native.get();
    if (!source) return fail(e, "shared backing has neither a complete guest alias nor an existing read view");
    uint64_t digest = 14695981039346656037ull;
    for (uint64_t offset = 0; offset < size; ++offset) {
      if (!(offset & 4095) && !frozen()) return fail(e, "shared backing observation cancelled");
      digest ^= source[offset]; digest *= 1099511628211ull;
    }
    state = {found->second.logical_id, size, digest};
    captured.emplace(&native, state);
    result.backing_bytes += size; ++result.backing_count;
    return true;
  };
  for (const auto& memory : memories) {
    shared_memory::State state;
    if (!shared_memory::capture(memory.first, *memory.second, reader, state, error)) return false;
    result.states.push_back({lv2_memory::id_base, state.guest_id, std::move(state.words)});
  }
  std::sort(result.states.begin(), result.states.end(), [](const auto& a, const auto& b) {
    return a.native_type != b.native_type ? a.native_type < b.native_type : a.guest_id < b.guest_id;
  });
  if (!frozen()) return fail(error, "shared resource observation cancelled");
  output = std::move(result); error.clear(); return true;
}
}
