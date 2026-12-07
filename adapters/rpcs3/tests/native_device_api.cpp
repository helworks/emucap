#include "native_vblank.h"
#include "native_hle_commands.h"
#include "native_rsx_turn.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
using Sync=bool(*)(cpu_thread&,uint64_t,std::optional<uint64_t>&,std::string&);
using PpuSync=bool(*)(ppu_thread&,uint64_t,std::optional<uint64_t>&,std::string&);
using Prepare=bool(*)(cpu_thread&,std::optional<uint64_t>&,std::string&);
using HleSync=bool(*)(cpu_thread&,std::string&);
using Can=bool(*)(cpu_thread&);
static_assert(std::is_same_v<decltype(static_cast<Sync>(&emucap_rpcs3::native_vblank::synchronize)),Sync>);
static_assert(std::is_same_v<decltype(static_cast<PpuSync>(&emucap_rpcs3::native_vblank::synchronize)),PpuSync>);
static_assert(std::is_same_v<decltype(static_cast<Prepare>(&emucap_rpcs3::native_rsx_turn::prepare)),Prepare>);
static_assert(std::is_same_v<decltype(static_cast<HleSync>(&emucap_rpcs3::native_hle_commands::synchronize)),HleSync>);
static_assert(std::is_same_v<decltype(static_cast<Can>(&emucap_rpcs3::native_scheduler::can_reacquire)),Can>);
