// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_boundary.h"
#include "native_scheduler.h"
#include "Emu/emucap/emucap_rpcs3.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Utilities/Thread.h"
#include <atomic>

namespace emucap_rpcs3::native_boundary {
namespace {
BoundaryQueue requests;
thread_local Frozen* current = nullptr;
std::atomic<uint64_t> retained_generation{0};
void wake_cpus() {
  auto wake = [](u32, cpu_thread& cpu) { cpu.notify(); };
  if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>()) idm::select<named_thread<ppu_thread>>(wake);
  if (g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>()) idm::select<named_thread<spu_thread>>(wake);
}
}
bool Frozen::valid() const {
  const auto* pause = emucap_rpcs3_pause_coordinator();
  return pause && pause->is_quiescent(generation) && renderer &&
         !!renderer->external_interrupt_ack && !Emu.IsStopped();
}
void retain(Frozen& boundary) {
  boundary.retain_until_resume = true;
  retained_generation.store(boundary.generation, std::memory_order_release);
}
bool retained() {
  const auto generation = retained_generation.load(std::memory_order_acquire);
  const auto* pause = emucap_rpcs3_pause_coordinator();
  return generation && pause && pause->is_quiescent(generation);
}
std::shared_ptr<BoundaryQueue::Ticket> enqueue(Action action) {
  return requests.enqueue([action = std::move(action)](auto position, std::string& error) {
    if (!current || !current->valid() || current->position.tick != position.tick ||
        current->position.actor != position.actor || current->position.sequence != position.sequence) {
      error = "RPC controller has no matching frozen logical boundary"; return false;
    }
    return action(*current, error);
  });
}
static bool poll_impl(ppu_thread& ppu, bool blocked) {
  if (!requests.has_pending()) return true;
  std::string error;
  const bool ok = (blocked ? visit_wait : visit)(ppu, [](Frozen& boundary, std::string& failure) {
    current = &boundary;
    const bool executed = requests.execute(boundary.position, failure);
    current = nullptr;
    return executed;
  }, error);
  if (!ok) requests.cancel();
  return ok;
}
bool poll(ppu_thread& ppu) { return poll_impl(ppu, false); }
bool poll_wait(ppu_thread& ppu) { return poll_impl(ppu, true); }
static bool visit_impl(ppu_thread& ppu, Action action, std::string& error, bool reacquire) {
  auto* pause = emucap_rpcs3_pause_coordinator();
  auto* renderer = ::rsx::get_current_renderer();
  if (!pause || !renderer) { error = "RPC frozen controller is unavailable"; return false; }
  const auto position = native_scheduler::checkpoint();
  if (position.actor != ppu.id) { error = "RPC controller does not own the logical actor"; return false; }
  // Withdraw reservation/passive VM ownership before waiting for other CPUs.
  // The current CPU now acts as the controller, retaining the core token; no
  // native/IDM/core lock is held while excluding auxiliary and renderer writers.
  lv2_obj::prepare_for_sleep(ppu);
  const uint64_t generation = pause->request_pause();
  SafeWait own_wait;
  if (!generation || !own_wait) {
    if (generation) pause->resume(generation);
    error = "RPC controller cannot acknowledge its own boundary"; return false;
  }
  wake_cpus();
  bool held = false;
  bool retain = false;
  bool ok = pause->wait_until_quiescent(generation);
  if (ok) {
    renderer->external_interrupt_lock++;
    held = true;
    while (!renderer->external_interrupt_ack && !renderer->is_stopped() && pause->is_quiescent(generation))
      thread_ctrl::wait_for(1000);
    Frozen boundary{{position.tick, position.actor, position.sequence}, generation, renderer};
    ok = boundary.valid();
    if (ok) {
      try { ok = action(boundary, error); }
      catch (const std::exception& e) { error = e.what(); ok = false; }
      catch (...) { error = "RPC frozen controller callback threw"; ok = false; }
      retain = boundary.retain_until_resume;
    }
  }
  if (retain) {
    // The controller still owns its token and renderer hold. Startup may now
    // acquire its independent backend halt acknowledgement. Only explicit
    // resume/cancel releases this CPU; there is no renderer gap at handoff.
    const bool permitted = own_wait.finish();
    if (held) renderer->unpause();
    retained_generation.store(0, std::memory_order_release);
    return ok && permitted && (!reacquire || !ppu.check_state());
  }
  if (held) renderer->unpause();
  const bool resumed = pause->resume(generation);
  if (!own_wait.finish()) return false;
  if ((!ok || !resumed) && error.empty()) error = "RPC frozen controller cancelled";
  return ok && resumed && (!reacquire || !ppu.check_state());
}
bool visit(ppu_thread& ppu, Action action, std::string& error) { return visit_impl(ppu, std::move(action), error, true); }
bool visit_wait(ppu_thread& ppu, Action action, std::string& error) { return visit_impl(ppu, std::move(action), error, false); }
void cancel() { requests.cancel(); }
}
