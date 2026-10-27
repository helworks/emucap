// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_vm.h"
#include "Emu/Memory/vm_reservation.h"
#include <array>
namespace vm {
extern std::array<atomic_t<reservation_waiter_t, 128>, 1024> g_resrv_waiters_count;
}
namespace emucap_rpcs3::native_vm {
bool capture_reservations(const std::function<bool()>& frozen, Words& output, std::string& error) {
  if (!frozen || !frozen()) { error = "reservation capture requires frozen writers"; return false; }
  Words words;
  constexpr size_t versions = sizeof(vm::g_reservations) / 64;
  static_assert(versions == 512);
  words.emplace_back("vm.reservations.count", versions);
  for (size_t i = 0; i < versions; ++i) {
    // reservation_acquire selects the first typed u64 of each 64-byte slot.
    // Include the exact version AND lock bits; padding is not emulated state.
    const auto value = vm::reservation_acquire(static_cast<uint32_t>(i * 128)).load();
    words.emplace_back("vm.reservation." + std::to_string(i), value);
  }
  words.emplace_back("vm.reservation_waiters.count", vm::g_resrv_waiters_count.size());
  for (size_t i = 0; i < vm::g_resrv_waiters_count.size(); ++i) {
    const auto value = vm::g_resrv_waiters_count[i].load();
    const auto prefix = "vm.reservation_waiter." + std::to_string(i);
    words.emplace_back(prefix + ".wait_flag", value.wait_flag);
    words.emplace_back(prefix + ".waiters_count", value.waiters_count);
  }
  if (!frozen()) { error = "reservation capture cancelled"; return false; }
  output = std::move(words); error.clear(); return true;
}
bool reservation_notification(const void* address, uint32_t& slot) {
  for (uint32_t i = 0; i < vm::g_resrv_waiters_count.size(); ++i) {
    if (address == &vm::g_resrv_waiters_count[i].raw().wait_flag) { slot = i; return true; }
  }
  return false;
}
}
