// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_ppu.h"
#include "native_scheduler.h"
#include "Emu/Cell/PPUThread.h"
#include "util/serialization.hpp"
#include "Emu/IdManager.h"
#include <algorithm>
#include <map>
namespace emucap_rpcs3::native_ppu {
bool capture(bool logical_waits_observed, std::vector<ppu_state::State>& output, std::string& error) {
  std::map<const ppu_thread*, uint32_t> references;
  if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
    idm::select<named_thread<ppu_thread>>([&](u32 id, ppu_thread& ppu) { references.emplace(&ppu, id); }, idm::unlocked);
  std::vector<ppu_state::State> states;
  auto resolve_ppu = [&](const ppu_thread* ppu, uint32_t& id, std::string& e) {
    if (const auto found = references.find(ppu); found != references.end()) { id = found->second; return true; }
    e = "PPU control queue reference is outside the pinned guest-ID inventory"; return false;
  };
  auto resolve_command = [](uint32_t, uint64_t, std::vector<uint64_t>&, std::string& e) {
    e = "native PPU HLE/callback command needs a verified logical catalog identity"; return false;
  };
  for (const auto& reference : references) {
    ppu_state::State state;
    if (!ppu_state::capture(*reference.first, {logical_waits_observed, native_scheduler::enabled()}, resolve_ppu, resolve_command, state, error)) {
      error += " (PPU " + std::to_string(reference.second) + ", flags=" + std::to_string(static_cast<uint32_t>(reference.first->state.load())) + ")";
      return false;
    }
    states.push_back(std::move(state));
  }
  std::sort(states.begin(), states.end(), [](const auto& a, const auto& b) { return a.guest_id < b.guest_id; });
  output = std::move(states); error.clear(); return true;
}
}
