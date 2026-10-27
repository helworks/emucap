// emucap deterministic mode for Cemu (Wii U).
//
// Cemu normally derives guest time from the host TSC, runs the GPU command processor, the vsync
// timer and the IOSU services on free-running host threads, and seeds account data from the host
// entropy pool, so two launches of the same title diverge within a few frames. With
// EMUCAP_DETERMINISTIC set (emucap-cemu-host sets it for managed launches) this module makes the
// whole machine a function of the guest instruction stream:
//
//  - CPU: single-core interpreter only (ActiveSettings::GetCPUMode), so the one scheduler thread
//    runs every guest thread as a fiber with the deterministic instruction quantum.
//  - Time: the guest time base counts interpreted instructions plus idle time. When no guest
//    thread is runnable the scheduler advances time by a fixed step instead of waiting on the host.
//  - GPU: lockstep. The GPU thread only runs during a turn the CPU grants at each scheduler pass,
//    and ends the turn at its next wait point (no command data, a memory wait, a flip wait). Vsync
//    is raised from emulated time and delivered at the start of a GPU turn; occlusion queries and
//    texture readbacks are always force-finished, so GPU results reach guest memory at the same
//    guest instruction in every run.
//  - IOSU: requests are serviced by host threads; the CPU waits until every IOS message queue is
//    drained and every service thread is back waiting for work right after it submits a guest IPC
//    request, after every HLE call and at every scheduler pass, so a reply always lands at the
//    same guest instruction. IOSU timers fire from emulated time at the scheduler passes.
//  - Host wall clock (RTC) and account UUIDs come from fixed values.
//
// While a frozen stop parks the GPU thread at a frame boundary, the CPU waits for the GPU turn to
// end, so a frozen stop is an emulator-wide pause.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Common/precompiled.h"
#include "emucap_cemu_det.h"
#include "emucap_cemu.h"
#include "emucap_cemu_ios.h"

#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Espresso/Const.h"
#include "Cafe/OS/libs/gx2/GX2_Command.h"

#include <condition_variable>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <thread>

void LatteTiming_signalVsync();
void LatteQuery_UpdateFinishedQueries();
void LatteTextureReadback_UpdateFinishedTransfers(bool forceFinish);
void LatteAsyncCommands_checkAndExecute();

namespace iosu
{
	namespace kernel
	{
		void IOS_EmucapFireDueTimers();
	}
}

uint64_t g_emucap_det_instructions = 0;
static bool emucap_det_trace_on();

namespace
{
	bool read_enabled()
	{
		const char* v = std::getenv("EMUCAP_DETERMINISTIC");
		return v && v[0] && v[0] != '0';
	}

	// One emulated cycle per interpreted instruction; idle passes advance 50 us of guest time.
	constexpr uint64_t kIdleStepCycles = Espresso::CORE_CLOCK / 20000;
	// 59.94 Hz.
	constexpr uint64_t kVsyncCycles = Espresso::CORE_CLOCK * 1001 / 60000;

	uint64_t s_idle_cycles = 0;
	uint64_t s_turns = 0;
	uint64_t s_ios_messages = 0;
	uint64_t s_vsyncs = 0;
	uint64_t s_hle_calls = 0;
	uint64_t s_next_vsync = kVsyncCycles;

	// GPU turn hand-off.
	std::mutex s_turn_mutex;
	std::condition_variable s_turn_cv;
	bool s_gpu_registered = false;
	bool s_gpu_turn = false;
	uint32_t s_vsync_pending = 0;
	thread_local bool t_gpu_in_turn = false;

	// IOSU activity.
	std::mutex s_ios_mutex;
	emucap_cemu_ios::Dispatch s_ios_dispatch;
	int64_t s_ios_queued = 0;
	int64_t s_ios_active = 0;
	std::thread::id s_cpu_thread;
	thread_local uint64_t t_ios_ticket = 0;

	void ios_wait_quiet()
	{
		s_ios_dispatch.wait_quiet();
	}

	// GPU thread, holding a fresh turn: deliver what became due while the CPU ran.
	void gpu_turn_started()
	{
		t_gpu_in_turn = true;
		uint32_t vsyncs;
		{
			std::lock_guard lock(s_turn_mutex);
			vsyncs = s_vsync_pending;
			s_vsync_pending = 0;
		}
		s_vsyncs += vsyncs;
		for (uint32_t i = 0; i < vsyncs; i++)
		{
			LatteTiming_signalVsync();
			LatteQuery_UpdateFinishedQueries();
			LatteTextureReadback_UpdateFinishedTransfers(true);
		}
		LatteAsyncCommands_checkAndExecute();
	}
}

bool emucap_det_enabled()
{
	static const bool enabled = read_enabled();
	return enabled;
}

uint64_t emucap_det_cycles()
{
	return g_emucap_det_instructions + s_idle_cycles;
}

uint64_t emucap_det_micros()
{
	return emucap_det_cycles() / (Espresso::CORE_CLOCK / 1000000);
}

int64_t emucap_det_unix_time()
{
	const char* v = std::getenv("EMUCAP_FIXED_TIME");
	if (v && v[0])
		return std::strtoll(v, nullptr, 10);
	return 1700000000; // 2023-11-14T22:13:20Z
}

void emucap_det_gpu_turn()
{
	emucap_cemu_publish_cpu();
	std::unique_lock lock(s_turn_mutex);
	s_turn_cv.wait(lock, [] { return s_gpu_registered; });
	s_gpu_turn = true;
	s_turns++;
	s_turn_cv.notify_all();
	s_turn_cv.wait(lock, [] { return !s_gpu_turn; });
}

void emucap_det_cpu_sync(bool idle)
{
	if (emucap_det_trace_on())
		std::fprintf(stderr, "[emucap-det] sync %d instr %llu idle %llu ios %llu turns %llu hle %llu rp %lld vs %llu\n", idle ? 1 : 0,
			(unsigned long long)g_emucap_det_instructions, (unsigned long long)s_idle_cycles,
			(unsigned long long)s_ios_messages, (unsigned long long)s_turns, (unsigned long long)s_hle_calls,
			gxRingBufferReadPtr && gx2WriteGatherPipe.gxRingBuffer ? (long long)(gxRingBufferReadPtr - gx2WriteGatherPipe.gxRingBuffer) : -1LL,
			(unsigned long long)s_vsyncs);
	if (idle)
		s_idle_cycles += kIdleStepCycles;
	iosu::kernel::IOS_EmucapFireDueTimers();
	ios_wait_quiet();
	const uint64_t now = emucap_det_cycles();
	uint32_t due = 0;
	while (now >= s_next_vsync)
	{
		s_next_vsync += kVsyncCycles;
		due++;
	}
	if (LatteGPUState.gx2InitCalled == 0)
		return; // before GX2Init a vsync has no effect and the GPU does not process commands
	{
		std::lock_guard lock(s_turn_mutex);
		s_vsync_pending += due;
	}
	emucap_det_gpu_turn();
	// GPU work may have queued IOSU requests (none today) or woken guest threads; settle IOSU.
	ios_wait_quiet();
}

void emucap_det_gpu_register()
{
	std::unique_lock lock(s_turn_mutex);
	s_gpu_registered = true;
	s_turn_cv.notify_all();
	s_turn_cv.wait(lock, [] { return s_gpu_turn; });
	lock.unlock();
	gpu_turn_started();
}

void emucap_det_gpu_yield()
{
	t_gpu_in_turn = false;
	std::unique_lock lock(s_turn_mutex);
	s_gpu_turn = false;
	s_turn_cv.notify_all();
	s_turn_cv.wait(lock, [] { return s_gpu_turn; });
	lock.unlock();
	gpu_turn_started();
}

bool emucap_det_gpu_in_turn()
{
	return t_gpu_in_turn;
}

void emucap_det_ios_settle()
{
	ios_wait_quiet();
}

void emucap_det_after_hle()
{
	s_hle_calls++;
	ios_wait_quiet();
}

[[noreturn]] void emucap_det_unsupported(const char* operation)
{
	std::fprintf(stderr, "[emucap] deterministic mode rejects unsupported external/device operation: %s\n", operation);
	std::fflush(stderr);
	std::_Exit(70);
}

void emucap_det_ios_register_cpu()
{
	std::lock_guard lock(s_ios_mutex);
	s_cpu_thread = std::this_thread::get_id();
}

uint64_t emucap_det_ios_message_sent()
{
	std::lock_guard lock(s_ios_mutex);
	if (s_cpu_thread != std::thread::id{} && std::this_thread::get_id() != s_cpu_thread && !t_ios_ticket)
		emucap_det_unsupported("IOSU message from a host thread without logical service ownership");
	s_ios_queued++;
	s_ios_messages++;
	if (emucap_det_trace_on())
		std::fprintf(stderr, "[emucap-det] ios-send instr %llu q %lld a %lld\n", (unsigned long long)g_emucap_det_instructions,
			(long long)s_ios_queued, (long long)s_ios_active);
	return s_ios_dispatch.enqueue();
}

void emucap_det_ios_require_owner()
{
	std::lock_guard lock(s_ios_mutex);
	if (!t_ios_ticket && std::this_thread::get_id() != s_cpu_thread)
		emucap_det_unsupported("IOSU reply from a host thread without logical service ownership");
}

void emucap_det_ios_receive_enter()
{
	if (!t_ios_ticket)
		return;
	std::lock_guard lock(s_ios_mutex);
	s_ios_active--;
	try { s_ios_dispatch.release(t_ios_ticket); }
	catch (const std::exception& e) { emucap_det_unsupported(e.what()); }
	t_ios_ticket = 0;
}

void emucap_det_ios_receive_got(uint64_t ticket)
{
	if (t_ios_ticket) emucap_det_unsupported("nested IOSU dispatch retained service ownership");
	try { s_ios_dispatch.acquire(ticket); }
	catch (const std::exception& e) { emucap_det_unsupported(e.what()); }
	std::lock_guard lock(s_ios_mutex);
	s_ios_queued--;
	t_ios_ticket = ticket;
	s_ios_active++;
}

// Diagnostics: EMUCAP_DET_TRACE=1 logs the determinism counters (instructions, idle time, IOSU
// messages, GPU turns, HLE calls, ring read offset, vsyncs) at every scheduler pass, IOSU message
// and frame boundary to stderr, so two runs can be diffed to the first diverging pass.
static bool emucap_det_trace_on()
{
	static const bool on = [] { const char* v = std::getenv("EMUCAP_DET_TRACE"); return v && v[0] == '1'; }();
	return on;
}

void emucap_det_trace_frame(uint64_t frame)
{
	if (!emucap_det_trace_on())
		return;
	std::fprintf(stderr, "[emucap-det] frame %llu instr %llu idle %llu turns %llu vsyncs %llu ios %llu\n",
		(unsigned long long)frame, (unsigned long long)g_emucap_det_instructions, (unsigned long long)s_idle_cycles,
		(unsigned long long)s_turns, (unsigned long long)s_vsyncs, (unsigned long long)s_ios_messages);
}
