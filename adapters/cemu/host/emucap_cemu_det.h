// emucap deterministic mode for Cemu (see emucap_cemu_det.cpp).
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>

// True when EMUCAP_DETERMINISTIC is set (emucap-cemu-host sets it for managed launches).
bool emucap_det_enabled();

// ---- emulated time ----------------------------------------------------------------------------

// Interpreter instruction counter (PPCInterpreterSlim_executeInstruction increments it).
extern uint64_t g_emucap_det_instructions;
// Emulated Espresso core cycles since the title started: executed instructions plus idle time.
uint64_t emucap_det_cycles();
// Fixed host wall-clock replacement, seconds since the Unix epoch (EMUCAP_FIXED_TIME).
int64_t emucap_det_unix_time();

// ---- CPU side (the single scheduler thread) ---------------------------------------------------

// Called at every scheduler pass (__OSCheckSystemEvents). `idle` is true when no guest thread is
// runnable on any core. Advances idle time, fires due IOSU timers, waits for IOSU to go quiet,
// raises due vsyncs and gives the GPU thread its turn.
void emucap_det_cpu_sync(bool idle);
// Let the GPU run until its next wait point (used by CPU-side waits on GPU work).
void emucap_det_gpu_turn();

// ---- GPU side ---------------------------------------------------------------------------------

// GPU thread, right before it starts processing the ring buffer: wait for the first turn.
void emucap_det_gpu_register();
// GPU thread, at every wait point (replaces the host-timed vsync check): end the turn and wait
// for the next one, then deliver due vsyncs.
void emucap_det_gpu_yield();
// True on the GPU thread while it holds a turn (frame boundaries only count then).
bool emucap_det_gpu_in_turn();

// ---- IOSU accounting --------------------------------------------------------------------------

// IOS message queue traffic and service-thread activity, so the CPU can wait until IOSU is idle.
uint64_t emucap_det_ios_message_sent(); // returns the global logical dispatch ticket
void emucap_det_ios_register_cpu();
void emucap_det_ios_require_owner();
void emucap_det_ios_receive_enter();   // a thread enters IOS_ReceiveMessage
void emucap_det_ios_receive_got(uint64_t ticket); // acquire FIFO service ownership
[[noreturn]] void emucap_det_unsupported(const char* operation);
// CPU thread, after every HLE call: if the call handed work to IOSU, wait until IOSU went idle,
// so replies land at the instruction that sent the request, not whenever a host thread got to it.
void emucap_det_after_hle();
// Wait until IOSU is idle (every queued message taken and every service thread waiting again).
void emucap_det_ios_settle();
// Emulated microseconds for IOSU timers.
uint64_t emucap_det_micros();

// Diagnostics: logs the determinism counters at a guest frame boundary when EMUCAP_DET_TRACE=1.
void emucap_det_trace_frame(uint64_t frame);
