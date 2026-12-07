#include "native_boundary.h"
#include "native_replay.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
using GenericPoll=bool(*)(cpu_thread&);
using PpuPoll=bool(*)(ppu_thread&);
using GenericVisit=bool(*)(cpu_thread&,emucap_rpcs3::native_boundary::Action,std::string&);
using PpuVisit=bool(*)(ppu_thread&,emucap_rpcs3::native_boundary::Action,std::string&);
static_assert(std::is_same_v<decltype(static_cast<GenericPoll>(&emucap_rpcs3::native_boundary::poll)),GenericPoll>);
static_assert(std::is_same_v<decltype(static_cast<PpuPoll>(&emucap_rpcs3::native_boundary::poll)),PpuPoll>);
static_assert(std::is_same_v<decltype(static_cast<GenericVisit>(&emucap_rpcs3::native_boundary::visit)),GenericVisit>);
static_assert(std::is_same_v<decltype(static_cast<PpuVisit>(&emucap_rpcs3::native_boundary::visit)),PpuVisit>);
static_assert(std::is_same_v<decltype(static_cast<GenericPoll>(&emucap_rpcs3::native_replay::checkpoint)),GenericPoll>);
static_assert(std::is_same_v<decltype(static_cast<PpuPoll>(&emucap_rpcs3::native_replay::checkpoint)),PpuPoll>);
// Actual derived-to-base conversions: no cast to a fabricated PPU.
bool actual_spu_callers(spu_thread&spu) {
 return emucap_rpcs3::native_boundary::poll(static_cast<cpu_thread&>(spu))&&
        emucap_rpcs3::native_replay::checkpoint(static_cast<cpu_thread&>(spu));
}

static_assert(std::is_same_v<decltype(static_cast<GenericPoll>(&emucap_rpcs3::native_boundary::poll_wait)),GenericPoll>);
static_assert(std::is_same_v<decltype(static_cast<PpuPoll>(&emucap_rpcs3::native_boundary::poll_wait)),PpuPoll>);
static_assert(std::is_same_v<decltype(static_cast<GenericVisit>(&emucap_rpcs3::native_boundary::visit_wait)),GenericVisit>);
static_assert(std::is_same_v<decltype(static_cast<PpuVisit>(&emucap_rpcs3::native_boundary::visit_wait)),PpuVisit>);
static_assert(std::is_same_v<decltype(static_cast<GenericPoll>(&emucap_rpcs3::native_replay::checkpoint_wait)),GenericPoll>);
static_assert(std::is_same_v<decltype(static_cast<PpuPoll>(&emucap_rpcs3::native_replay::checkpoint_wait)),PpuPoll>);
