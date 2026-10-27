"""Apply the emucap deterministic-mode edits to a Xenia Canary checkout (run from its root).

Deterministic mode is on when EMUCAP_XENIA_DETERMINISTIC is set to a non-zero value (the
emucap-xenia-host wrapper sets it). These hooks provide emulated guest time and synchronized
ring submissions. General scheduling of guest threads and asynchronous devices remains open:

- Guest time (mftb, KeQuery*, the KeTimeStampBundle, Sleep) is an emulated tick counter. A
  timebase read advances it by one microsecond, KeDelayExecutionThread advances it by the
  requested interval without sleeping, and every guest swap moves it to the next 1/60 s frame
  time. The guest system time starts at a fixed date.
- The 1 ms host timer that rewrote the KeTimeStampBundle and the host-paced vblank thread are
  off; the bundle is refreshed when guest time advances, and a vblank (counter and interrupt
  callback) is raised on the command processor thread at each swap.
- Writing the ring buffer write pointer (CP_RB_WPTR) blocks the writing guest thread until the
  command processor has executed everything up to it (or stalls in WAIT_REG_MEM), so GPU-written
  memory (fences, read pointer write-back, resolves) is complete before the guest continues.
- The title's main thread calls g_emucap_thread_entry_hook before DLL thread-attach callbacks,
  queued APCs or its entry-point instruction (the controlled start).

Guest threads still run on host threads; a title with several concurrently runnable guest
threads is not made deterministic by these edits.
"""
from pathlib import Path


def edit(rel, old, new, count=1):
    p = Path(rel)
    t = p.read_text()
    assert t.count(old) == count, (rel, old[:70], t.count(old))
    p.write_text(t.replace(old, new))


# ---- emulated guest time (xenia-base) -------------------------------------------------------
edit("src/xenia/base/clock.h",
     "  static uint64_t QueryGuestTickCount();\n",
     "  static uint64_t QueryGuestTickCount();\n\n"
     "  // emucap deterministic mode (EMUCAP_XENIA_DETERMINISTIC): guest time is an emulated tick\n"
     "  // counter that only guest progress advances.\n"
     "  static bool emucap_deterministic();\n"
     "  // A guest timebase read: advances emulated time by one microsecond and returns it.\n"
     "  static uint64_t EmucapReadTimebase();\n"
     "  // Advance emulated time by `ticks` guest ticks (a guest sleep).\n"
     "  static void EmucapAdvance(uint64_t ticks);\n"
     "  // A guest swap: move emulated time to the next 1/60 s frame time.\n"
     "  static void EmucapFrameBoundary();\n")
edit("src/xenia/base/clock.cc",
     "#include <mutex>\n",
     "#include <atomic>\n#include <cstdlib>\n#include <mutex>\n")
edit("src/xenia/base/clock.cc",
     "namespace xe {\n\n// Time scalar applied to all time operations.\n",
     "namespace xe {\n\n"
     "// emucap: 2024-01-01T00:00:00Z as a FILETIME, the guest system time at boot in deterministic\n"
     "// mode.\n"
     "constexpr uint64_t kEmucapBootSystemTime = 133485408000000000ull;\n"
     "static std::atomic<uint64_t> emucap_ticks_{0};\n\n"
     "bool Clock::emucap_deterministic() {\n"
     "  static const bool deterministic = [] {\n"
     "    const char* value = std::getenv(\"EMUCAP_XENIA_DETERMINISTIC\");\n"
     "    return value && value[0] && !(value[0] == '0' && value[1] == 0);\n"
     "  }();\n"
     "  return deterministic;\n"
     "}\n\n"
     "// Time scalar applied to all time operations.\n")
edit("src/xenia/base/clock.cc",
     "uint64_t guest_system_time_base_ = Clock::QueryHostSystemTime();\n",
     "uint64_t guest_system_time_base_ = Clock::emucap_deterministic()\n"
     "                                      ? kEmucapBootSystemTime\n"
     "                                      : Clock::QueryHostSystemTime();\n")
# Setup used to overwrite the canonical date before creating kernel threads. Their creation
# timestamps are guest-visible and must use the same boot epoch on every process/replay.
edit("src/xenia/emulator.cc",
     "  Clock::set_guest_system_time_base(Clock::QueryHostSystemTime());\n",
     "  if (!Clock::emucap_deterministic()) {\n"
     "    Clock::set_guest_system_time_base(Clock::QueryHostSystemTime());\n"
     "  }\n")
edit("src/xenia/base/clock.cc",
     "uint64_t UpdateGuestClock() {\n",
     "uint64_t UpdateGuestClock() {\n"
     "  if (Clock::emucap_deterministic()) {\n"
     "    return emucap_ticks_.load();\n"
     "  }\n")
edit("src/xenia/base/clock.cc",
     "inline uint64_t QueryGuestSystemTimeOffset() {\n  if (cvars::clock_no_scaling) {\n",
     "inline uint64_t QueryGuestSystemTimeOffset() {\n"
     "  if (cvars::clock_no_scaling && !Clock::emucap_deterministic()) {\n")
edit("src/xenia/base/clock.cc",
     "uint64_t Clock::QueryGuestSystemTime() {\n  if (cvars::clock_no_scaling) {\n",
     "uint64_t Clock::QueryGuestSystemTime() {\n"
     "  if (cvars::clock_no_scaling && !emucap_deterministic()) {\n")
edit("src/xenia/base/clock.cc",
     "uint64_t Clock::QueryGuestInterruptTime() {\n",
     "uint64_t Clock::EmucapReadTimebase() {\n"
     "  const uint64_t step = std::max<uint64_t>(guest_tick_frequency_ / 1000000, 1);\n"
     "  return emucap_ticks_.fetch_add(step) + step;\n"
     "}\n\n"
     "void Clock::EmucapAdvance(uint64_t ticks) { emucap_ticks_.fetch_add(ticks); }\n\n"
     "void Clock::EmucapFrameBoundary() {\n"
     "  const uint64_t frame = std::max<uint64_t>(guest_tick_frequency_ / 60, 1);\n"
     "  uint64_t now = emucap_ticks_.load();\n"
     "  uint64_t next;\n"
     "  do {\n"
     "    next = (now / frame + 1) * frame;\n"
     "  } while (!emucap_ticks_.compare_exchange_weak(now, next));\n"
     "}\n\n"
     "uint64_t Clock::QueryGuestInterruptTime() {\n"
     "  if (emucap_deterministic()) {\n"
     "    // 100 ns units since boot, like the guest system time offset.\n"
     "    return QueryGuestSystemTimeOffset();\n"
     "  }\n")

# ---- mftb ------------------------------------------------------------------------------------
edit("src/xenia/cpu/backend/x64/x64_sequences.cc",
     "    if (cvars::inline_loadclock) {\n",
     "    if (cvars::inline_loadclock && !Clock::emucap_deterministic()) {\n")
edit("src/xenia/cpu/backend/x64/x64_sequences.cc",
     "      if (cvars::clock_no_scaling && cvars::clock_source_raw) {\n",
     "      if (cvars::clock_no_scaling && cvars::clock_source_raw &&\n"
     "          !Clock::emucap_deterministic()) {\n")
edit("src/xenia/cpu/backend/x64/x64_sequences.cc",
     "  static uint64_t LoadClock(void* raw_context) {\n",
     "  static uint64_t LoadClock(void* raw_context) {\n"
     "    if (Clock::emucap_deterministic()) {\n"
     "      return Clock::EmucapReadTimebase();\n"
     "    }\n")

# ---- KeTimeStampBundle: no host timer --------------------------------------------------------
edit("src/xenia/kernel/kernel_state.cc",
     "  timestamp_timer_ = xe::threading::HighResolutionTimer::CreateRepeating(\n"
     "      std::chrono::milliseconds(1),\n"
     "      [this]() { this->UpdateKeTimestampBundle(); });\n",
     "  // emucap deterministic mode refreshes the bundle when guest time advances instead.\n"
     "  if (!Clock::emucap_deterministic()) {\n"
     "    timestamp_timer_ = xe::threading::HighResolutionTimer::CreateRepeating(\n"
     "        std::chrono::milliseconds(1),\n"
     "        [this]() { this->UpdateKeTimestampBundle(); });\n"
     "  }\n")

# ---- host-paced vblank thread off ------------------------------------------------------------
edit("src/xenia/gpu/graphics_system.cc",
     "            while (frame_limiter_worker_running_) {\n",
     "            while (frame_limiter_worker_running_) {\n"
     "              // emucap deterministic mode raises vblanks at guest swaps instead.\n"
     "              if (Clock::emucap_deterministic()) {\n"
     "                xe::threading::Sleep(std::chrono::milliseconds(100));\n"
     "                continue;\n"
     "              }\n")

edit("src/xenia/gpu/graphics_system.h",
     "  void MarkVblank();\n",
     " public:\n"
     "  // emucap deterministic mode: the command processor raises the vblank at each guest swap.\n"
     "  void EmucapMarkVblank() { MarkVblank(); }\n\n"
     " protected:\n"
     "  void MarkVblank();\n")

# ---- guest sleep advances emulated time, controlled start hook --------------------------------
edit("src/xenia/kernel/xthread.cc",
     "namespace xe {\nnamespace kernel {\n",
     "namespace xe {\nnamespace kernel {\n\n"
     "// emucap: called on the title's main thread before its first guest instruction (null unless\n"
     "// a managed launch installed the producer).\n"
     "void (*g_emucap_thread_entry_hook)() = nullptr;\n\n"
     "// emucap deterministic mode: a guest sleep advances emulated time by its interval and\n"
     "// returns without sleeping on the host.\n"
     "static X_STATUS EmucapDeterministicDelay(uint32_t alertable, uint64_t interval) {\n"
     "  const int64_t requested = static_cast<int64_t>(interval);\n"
     "  uint64_t hundred_ns = 0;\n"
     "  if (requested < 0) {\n"
     "    hundred_ns = static_cast<uint64_t>(-requested);\n"
     "  } else if (requested > 0) {\n"
     "    const uint64_t now = Clock::QueryGuestSystemTime();\n"
     "    hundred_ns = static_cast<uint64_t>(requested) > now\n"
     "                     ? static_cast<uint64_t>(requested) - now\n"
     "                     : 0;\n"
     "  }\n"
     "  const uint64_t frequency = Clock::guest_tick_frequency();\n"
     "  uint64_t ticks = hundred_ns / 10000000ull * frequency +\n"
     "                  hundred_ns % 10000000ull * frequency / 10000000ull;\n"
     "  Clock::EmucapAdvance(std::max<uint64_t>(ticks, 1));\n"
     "  kernel_state()->GetKeTimestampBundle();\n"
     "  kernel_state()->UpdateKeTimestampBundle();\n"
     "  if (alertable && xe::threading::AlertableSleep(std::chrono::milliseconds(0)) ==\n"
     "                       xe::threading::SleepResult::kAlerted) {\n"
     "    return X_STATUS_USER_APC;\n"
     "  }\n"
     "  return X_STATUS_SUCCESS;\n"
     "}\n")
edit("src/xenia/kernel/xthread.cc",
     "X_STATUS XThread::Delay(uint32_t processor_mode, uint32_t alertable,\n"
     "                        uint64_t interval) {\n",
     "X_STATUS XThread::Delay(uint32_t processor_mode, uint32_t alertable,\n"
     "                        uint64_t interval) {\n"
     "  if (Clock::emucap_deterministic()) {\n"
     "    return EmucapDeterministicDelay(alertable, interval);\n"
     "  }\n")
edit("src/xenia/kernel/xthread.cc",
     "  // Let the kernel know we are starting.\n"
     "  kernel_state()->OnThreadExecute(this);\n\n"
     "  // Dispatch any APCs that were queued before the thread was created first.\n",
     "  if (main_thread_ && g_emucap_thread_entry_hook) {\n"
     "    g_emucap_thread_entry_hook();\n"
     "  }\n\n"
     "  // Let the kernel know we are starting.\n"
     "  kernel_state()->OnThreadExecute(this);\n\n"
     "  // Dispatch any APCs that were queued before the thread was created first.\n")

# ---- synchronous command processor ------------------------------------------------------------
edit("src/xenia/gpu/command_processor.h",
     "#include <atomic>\n",
     "#include <atomic>\n#include <condition_variable>\n")
edit("src/xenia/gpu/command_processor.h",
     '#include "xenia/base/math.h"\n',
     '#include "xenia/base/clock.h"\n#include "xenia/base/math.h"\n')
edit("src/xenia/gpu/command_processor.h",
     "  std::atomic<uint32_t> write_ptr_index_;\n",
     "  std::atomic<uint32_t> write_ptr_index_;\n\n"
     "  // emucap deterministic mode: the command processor publishes how far it has executed the\n"
     "  // ring, and whether it stalls in WAIT_REG_MEM, to the guest thread that wrote CP_RB_WPTR.\n"
     "  void EmucapPublishProgress(bool stalled);\n"
     "  std::mutex emucap_det_mutex_;\n"
     "  std::condition_variable emucap_det_cv_;\n"
     "  uint32_t emucap_det_read_ = 0;\n"
     "  bool emucap_det_stalled_ = false;\n")
edit("src/xenia/gpu/command_processor.cc",
     "  write_ptr_index_ = value;\n"
     "  write_ptr_index_event_->SetBoostPriority();\n"
     "}\n",
     "  write_ptr_index_ = value;\n"
     "  write_ptr_index_event_->SetBoostPriority();\n"
     "  if (Clock::emucap_deterministic() &&\n"
     "      kernel::XThread::GetCurrentThread() != worker_thread_.get()) {\n"
     "    // The guest continues only once the command processor has executed the ring up to the\n"
     "    // new write pointer, so everything the GPU writes back is in place deterministically.\n"
     "    // An interrupt callback running on the command processor thread never waits.\n"
     "    std::unique_lock<std::mutex> lock(emucap_det_mutex_);\n"
     "    emucap_det_cv_.wait(lock, [&] {\n"
     "      return !worker_running_ || emucap_det_stalled_ ||\n"
     "             (emucap_det_read_ == value && write_ptr_index_.load() == value);\n"
     "    });\n"
     "  }\n"
     "}\n\n"
     "void CommandProcessor::EmucapPublishProgress(bool stalled) {\n"
     "  {\n"
     "    std::lock_guard<std::mutex> lock(emucap_det_mutex_);\n"
     "    emucap_det_read_ = read_ptr_index_;\n"
     "    emucap_det_stalled_ = stalled;\n"
     "  }\n"
     "  emucap_det_cv_.notify_all();\n"
     "}\n")
edit("src/xenia/gpu/command_processor.cc",
     "    if (read_ptr_writeback_ptr_) {\n"
     "      xe::store_and_swap<uint32_t>(\n"
     "          memory_->TranslatePhysical(read_ptr_writeback_ptr_), read_ptr_index_);\n"
     "    }\n",
     "    if (read_ptr_writeback_ptr_) {\n"
     "      xe::store_and_swap<uint32_t>(\n"
     "          memory_->TranslatePhysical(read_ptr_writeback_ptr_), read_ptr_index_);\n"
     "    }\n"
     "    if (Clock::emucap_deterministic()) {\n"
     "      EmucapPublishProgress(false);\n"
     "    }\n")
edit("src/xenia/gpu/pm4_command_processor_implement.h",
     "    if (!matched) {\n",
     "    if (!matched) {\n"
     "      if (Clock::emucap_deterministic()) {\n"
     "        // Waiting on memory the guest has yet to write: let the kicking guest go on.\n"
     "        EmucapPublishProgress(true);\n"
     "      }\n")
edit("src/xenia/gpu/pm4_command_processor_implement.h",
     "  } while (!matched);\n\n  return true;\n}\n",
     "  } while (!matched);\n\n"
     "  if (Clock::emucap_deterministic()) {\n"
     "    std::lock_guard<std::mutex> lock(emucap_det_mutex_);\n"
     "    emucap_det_stalled_ = false;\n"
     "  }\n"
     "  return true;\n}\n")
# A swap moves emulated time to the next frame and raises the vblank, before the producer
# boundary (whose hook edit apply-hooks.py adds right after ++counter_).
edit("src/xenia/gpu/pm4_command_processor_implement.h",
     "  ++counter_;\n"
     "  if (g_emucap_swap_hook) {\n",
     "  ++counter_;\n"
     "  if (Clock::emucap_deterministic()) {\n"
     "    Clock::EmucapFrameBoundary();\n"
     "    graphics_system_->EmucapMarkVblank();\n"
     "  }\n"
     "  if (g_emucap_swap_hook) {\n")
print("ok")
