// emucap producer integration for RPCS3 (PlayStation 3).
//
// build.sh copies this file into the RPCS3 work tree (rpcs3/Emu) and applies the hook patch. The
// producer is self-paced: requests run on its own service thread, initial frozen is ready and
// runtime pauses wait for cooperative CPU/auxiliary actors and a separate RSX acknowledgement,
// and step(n) uses RPCS3's pause-after-N-flips frame advance, so the guest stops at exactly the
// n-th emulated flip. The RSX flip hook counts flips and keeps the displayed buffer, read back from
// guest local memory (requires "Write Color Buffers"). cellPad port 0 reports the held buttons.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "stdafx.h"
#include "emucap_rpcs3.h"

#include "emucap_producer.h"

#include "Emu/System.h"
#include "Emu/IdManager.h"
#include "Emu/Memory/vm.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/CPU/CPUThread.h"
#include "Emu/Cell/lv2/sys_rsx.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

#if __has_include("emucap_build_id.h")
#include "emucap_build_id.h"
#endif
#ifndef EMUCAP_BUILD_ID
#define EMUCAP_BUILD_ID "unknown"
#endif

std::atomic<bool> g_emucap_pad_active{false};

namespace {
EmucapRpcs3Boot g_boot;
emucap_rpcs3::PauseCoordinator g_pause;
std::atomic<bool> g_managed{false};
}  // namespace
std::atomic<uint32_t> g_emucap_pad_digital1{0};
std::atomic<uint32_t> g_emucap_pad_digital2{0};

namespace {

using emucap_producer::CpuState;
using emucap_producer::FrameImage;
using emucap_producer::Json;
using emucap_producer::Region;

struct Button { const char* name; uint32_t d1; uint32_t d2; };
// cellPad digital masks (Emu/Io/pad_types.h).
const Button kButtons[] = {
	{"cross", 0, 0x40}, {"circle", 0, 0x20}, {"square", 0, 0x80}, {"triangle", 0, 0x10},
	{"l1", 0, 0x04}, {"r1", 0, 0x08}, {"l2", 0, 0x01}, {"r2", 0, 0x02},
	{"select", 0x01, 0}, {"start", 0x08, 0}, {"l3", 0x02, 0}, {"r3", 0x04, 0},
	{"up", 0x10, 0}, {"right", 0x20, 0}, {"down", 0x40, 0}, {"left", 0x80, 0},
};

std::atomic<uint64_t> g_flips{0};
std::mutex g_frame_mutex;
FrameImage g_frame;

// Wait for an emulator state change with no host-time limit. Only the requested state,
// explicit guest stop, or lifecycle cancellation determines the result.
void wait_until(const std::function<bool()>& done) {
	while (!done()) {
		if (g_boot.cancelled()) throw std::runtime_error("RPCS3 operation cancelled");
		if (Emu.IsStopped()) throw std::runtime_error("RPCS3 guest stopped");
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
}

// The service is a std::thread, so use an explicit acknowledgement rather than
// BlockingCallFromMainThread's named_thread contract. A cancelled queued callback
// retains its shared completion object and never touches the backend.
void on_main_thread(std::function<void()> action) {
	struct Completion {
		std::mutex mutex;
		std::condition_variable cv;
		bool done = false;
		std::string error;
	};
	auto completion = std::make_shared<Completion>();
	Emu.CallFromMainThread([completion, action = std::move(action)] {
		std::string error;
		try {
			if (g_boot.cancelled()) throw std::runtime_error("RPCS3 operation cancelled");
			action();
		} catch (const std::exception& e) {
			error = e.what();
		} catch (...) {
			error = "RPCS3 main-thread operation failed";
		}
		std::lock_guard<std::mutex> lock(completion->mutex);
		completion->error = error;
		completion->done = true;
		completion->cv.notify_all();
	}, nullptr, false);
	std::unique_lock<std::mutex> lock(completion->mutex);
	while (!completion->done && !g_boot.cancelled())
		completion->cv.wait_for(lock, std::chrono::milliseconds(2));
	if (g_boot.cancelled()) throw std::runtime_error("RPCS3 operation cancelled");
	if (!completion->error.empty()) throw std::runtime_error(completion->error);
}

class Rpcs3Backend : public emucap_producer::Backend {
public:
	explicit Rpcs3Backend(std::string content) : content_(std::move(content)) {
		auto read = [](uint64_t a, uint8_t* out, size_t n) {
			if (n == 0 || a + n > (1ull << 32)) return false;
			if (!vm::check_addr((u32)a, vm::page_readable, (u32)n)) return false;
			// Read through the unprotected sudo mirror: a frozen guest's RSX/surface-cache pages can be
			// access-protected in the g_base_addr view even though vm::check_addr reports them readable.
			std::memcpy(out, vm::g_sudo_addr + a, n);
			return true;
		};
		auto write = [](uint64_t a, const uint8_t* in, size_t n) {
			if (n == 0 || a + n > (1ull << 32)) return false;
			if (!vm::check_addr((u32)a, vm::page_writable, (u32)n)) return false;
			std::memcpy(vm::g_base_addr + a, in, n);
			return true;
		};
		// The 32-bit guest virtual address space (main memory 0x00010000.., user memory
		// 0x20000000.., RSX local memory 0xC0000000..). Unmapped pages fail the access.
		regions_.push_back({"vm", 1ull << 32, true, false, read, write});
		// Main memory as an offset-based window for batch reads.
		regions_.push_back({"main", 0x10000000, true, true, read, write});
	}

	std::string system() const override { return "ps3"; }
	std::string adapter() const override { return "rpcs3"; }
	std::string build() const override { return EMUCAP_BUILD_ID; }
	std::string content_path() const override { return content_; }
	std::vector<Region>& regions() override { return regions_; }
	std::vector<std::string> button_names() const override {
		std::vector<std::string> names;
		for (const auto& b : kButtons) names.push_back(b.name);
		return names;
	}
	void set_buttons(uint64_t mask) override {
		uint32_t d1 = 0, d2 = 0;
		for (size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++) {
			if (mask & (1ull << i)) {
				d1 |= kButtons[i].d1;
				d2 |= kButtons[i].d2;
			}
		}
		g_emucap_pad_digital1 = d1;
		g_emucap_pad_digital2 = d2;
	}
	void cpu_state(std::vector<CpuState>& out) override {
		out.clear();
		CpuState s;
		s.cpu_id = "ppu0";
		s.aliases = {"main", "cpu", "ppu"};
		bool found = false;
		idm::select<named_thread<ppu_thread>>([&](u32 id, ppu_thread& ppu) {
			if (found) return;
			found = true;
			for (int i = 0; i < 32; i++) s.registers.emplace_back("cpu.r" + std::to_string(i), ppu.gpr[i]);
			s.registers.emplace_back("cpu.pc", ppu.cia);
			s.registers.emplace_back("cpu.lr", ppu.lr);
			s.registers.emplace_back("cpu.ctr", ppu.ctr);
			s.registers.emplace_back("thread.id", id);
		});
		out.push_back(std::move(s));
	}
	bool supports_state() const override { return false; }
	bool save_state(std::vector<uint8_t>&, std::string& error) override { error = "RPCS3 savestates are not wired to emucap"; return false; }
	bool load_state(const std::vector<uint8_t>&, std::string& error) override { error = "RPCS3 savestates are not wired to emucap"; return false; }
	bool capture(FrameImage& image, std::string& error) override {
		const std::lock_guard<std::mutex> lock(g_frame_mutex);
		if (g_frame.rgb.empty()) { error = "no frame has been flipped yet"; return false; }
		image = g_frame;
		return true;
	}
	// Load parks in ready; Run(false) is deferred until the first resume/step.
	bool controlled_start() const override { return true; }
	bool wait_until_ready(std::string& error) override {
		if (boot_ready_) return true;
		if (!g_boot.wait(error)) return false;
		if (emucap_rpcs3_start_frozen_requested() && !Emu.IsReady()) {
			error = "RPCS3 controlled boot did not reach ready";
			return false;
		}
		wait_until([] { return Emu.IsReady() || Emu.IsRunning() || Emu.IsPaused(); });
		boot_ready_ = true;
		return true;
	}
	void cancel_pending() override {
		g_boot.cancel();
		g_pause.cancel();
	}
	// Called only on the service thread, or after that thread has been joined,
	// and before upstream destroys the renderer.
	void release_rsx() {
		if (halted_rsx_) {
			halted_rsx_->unpause();
			halted_rsx_ = nullptr;
		}
	}
	bool self_paced() const override { return true; }
	uint64_t frame_count() const override { return g_flips.load(); }
	void halt() override {
		std::string error;
		if (!wait_until_ready(error)) throw std::runtime_error(error);
		// BootGame returned successfully and Run has never been called. CPU and
		// renderer startup are still parked by the upstream ready/stop protocol.
		const bool ready = Emu.IsReady();
		if (!ready) {
			wait_until([] { return Emu.IsRunning() || Emu.IsPaused(); });
			on_main_thread([] {
				if (Emu.IsRunning()) Emu.Pause(false, false);
				if (!Emu.IsPaused()) throw std::runtime_error("RPCS3 could not pause");
			});
		}
		pause_generation_ = g_pause.request_pause();
		// Pause sets debug flags without notifying CPU state waiters. A CPU
		// already asleep for native scheduling must wake and reach its own
		// audited checkpoint; its old wait flag is not a cooperative ack.
		auto wake = [](u32, cpu_thread& cpu) { cpu.notify(); };
		if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
			idm::select<named_thread<ppu_thread>>(wake);
		if (g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())
			idm::select<named_thread<spu_thread>>(wake);
		if (!g_pause.wait_until_quiescent(pause_generation_))
			throw std::runtime_error("RPCS3 quiescence cancelled");
		if (ready) return;
		try {
			if (!halted_rsx_) {
				auto* renderer = rsx::get_current_renderer();
				if (!renderer) throw std::runtime_error("RPCS3 renderer is unavailable");
				// Same protocol as rsx::thread::pause(), with cancellation so
				// shutdown can join the service before destroying the renderer.
				renderer->external_interrupt_lock++;
				halted_rsx_ = renderer;
				wait_until([renderer] {
					return !!renderer->external_interrupt_ack || renderer->is_stopped();
				});
				if (renderer->is_stopped()) throw std::runtime_error("RPCS3 renderer stopped");
			}
			// CPU actors remain registered through HLE even when cpu_counter has
			// removed them. cpu_flag::wait alone is never an acknowledgement.
			if (g_boot.cancelled() || Emu.IsStopped())
				throw std::runtime_error("RPCS3 stopped while halting");
		} catch (...) {
			release_rsx();
			throw;
		}
	}
	void unhalt() override {
		release_rsx();
		if (pause_generation_ && !g_pause.resume(pause_generation_))
			throw std::runtime_error("RPCS3 resume cancelled");
		pause_generation_ = 0;
		on_main_thread([] {
			if (Emu.IsReady()) Emu.Run(false); // false controls playtime, not pause.
			else if (Emu.IsPaused()) Emu.Resume();
			else if (!Emu.IsRunning()) throw std::runtime_error("RPCS3 cannot resume");
		});
	}
	bool advance(uint64_t frames, int64_t /*deadline_ms*/, uint64_t& completed, std::string& error) override {
		completed = 0;
		halt();
		auto* renderer = rsx::get_current_renderer();
		if (!renderer) { error = "RPCS3 renderer is unavailable"; return false; }
		const uint64_t before = g_flips.load();
		renderer->emucap_pause_after_flips((u32)frames);
		unhalt();
		wait_until([] { return Emu.IsPaused() || Emu.IsStopped(); });
		if (Emu.IsStopped()) {
			completed = g_flips.load() - before;
			error = "guest_stopped";
			return false;
		}
		// IsPaused is published before CPU acknowledgements and the flip's
		// remaining RSX work. Confirm both before returning the frame result.
		halt();
		completed = g_flips.load() - before;
		return true;
	}
	std::vector<std::string> active_exceptions() const override {
		return {"rpcs3.execution.instruction-step-absent", "rpcs3.input-hold.port-zero-only"};
	}
	void extend_hello(Json& hello) const override {
		Json notes = Json::object();
		notes.set("frames", Json("step counts emulated flips; RPCS3 pauses itself at the n-th flip"));
		notes.set("determinism", Json("deterministic scheduling of multiple PPU threads and SPUs is not implemented"));
		notes.set("frozen", Json("initial stop waits for explicit boot completion; runtime stops wait for cooperative CPU actors through HLE, audited logical waits, VBlank/timer actors and a separate RSX acknowledgement; unaudited blocking work remains active until it reaches a checkpoint"));
		notes.set("screenshot", Json("the flipped display buffer read from RSX local memory (requires Write Color Buffers)"));
		notes.set("savestates", Json("not wired: RPCS3 savestates are boot-time containers, not in-process snapshots"));
		hello.set("capability_notes", notes);
	}

private:
	bool boot_ready_ = false;
	uint64_t pause_generation_ = 0;
	rsx::thread* halted_rsx_ = nullptr;
	std::string content_;
	std::vector<Region> regions_;
};

std::unique_ptr<Rpcs3Backend> g_backend;
std::unique_ptr<emucap_producer::Producer> g_producer;

}  // namespace

emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator() {
	return g_managed.load(std::memory_order_acquire) ? &g_pause : nullptr;
}

bool emucap_rpcs3_start_frozen_requested() {
	const char* frozen = std::getenv("EMUCAP_START_FROZEN");
	const char* port = std::getenv("EMUCAP_PORT");
	const char* token = std::getenv("EMUCAP_SESSION_TOKEN");
	const char* launch = std::getenv("EMUCAP_LAUNCH_ID");
	return frozen && std::strcmp(frozen, "1") == 0 && port && std::atoi(port) > 0 &&
		std::atoi(port) <= 65535 && token && token[0] && launch && launch[0];
}

void emucap_rpcs3_boot_completed(bool success, const std::string& error) {
	g_boot.complete(success, error);
}

void emucap_rpcs3_stop() {
	if (!g_producer) return;
	// Wake coordinator parks before producer join. Native waits retain upstream
	// Kill's notifications/abort path, which follows this service shutdown.
	g_pause.cancel();
	g_producer->stop();
	// Kill calls this before renderer teardown. Only the joined service owned
	// halted_rsx_, so releasing it here cannot race with halt()/advance().
	g_backend->release_rsx();
}

// EMUCAP_VFS_BUILD_PREFLIGHT_V1_BEGIN
extern "C" bool emucap_rpcs3_vfs_build_v1() {
#ifdef EMUCAP_RPCS3_NATIVE_VFS_V1
 return true;
#else
 return false;
#endif
}
static void emucap_rpcs3_check_vfs_build_v1() {
#ifndef EMUCAP_RPCS3_NATIVE_VFS_V1
 if(std::getenv("EMUCAP_RPCS3_VFS_PROFILE")||std::getenv("EMUCAP_RPCS3_VFS_BASE")||
    std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"))
  throw std::runtime_error("Native VFS profile requested from executable without compiled VFS ABI v1");
#endif
}
// EMUCAP_VFS_BUILD_PREFLIGHT_V1_END

void emucap_rpcs3_start(const std::string& content) {
	emucap_rpcs3_check_vfs_build_v1();
	if (g_producer) return;
	const char* env = std::getenv("EMUCAP_CONTENT");
	g_backend = std::make_unique<Rpcs3Backend>(env && env[0] ? std::string(env) : content);
	g_producer = std::make_unique<emucap_producer::Producer>(*g_backend);
	if (!g_producer->start()) {
		g_producer.reset();
		g_backend.reset();
		return;
	}
	g_emucap_pad_active = true;
	g_managed.store(true, std::memory_order_release);
}

void emucap_rpcs3_on_flip(rsx::thread* rsx, u32 buffer) {
	g_flips++;
	if (!g_producer || !rsx || buffer >= rsx->display_buffers_count) return;
	const RsxDisplayInfo& info = rsx->display_buffers[buffer];
	const u32 width = info.width, height = info.height, pitch = info.pitch;
	if (!width || !height || pitch < width * 4 || width > 4096 || height > 4096) return;
	const u32 address = rsx::get_address(info.offset, CELL_GCM_LOCATION_LOCAL);
	if (!address || !vm::check_addr(address, vm::page_readable, pitch * height)) return;
	const u8* src = vm::g_base_addr + address;
	const std::lock_guard<std::mutex> lock(g_frame_mutex);
	g_frame.width = (int)width;
	g_frame.height = (int)height;
	g_frame.rgb.resize((size_t)width * height * 3);
	for (u32 y = 0; y < height; y++) {
		const u8* row = src + (size_t)pitch * y;
		u8* out = &g_frame.rgb[(size_t)y * width * 3];
		for (u32 x = 0; x < width; x++) {
			// A8R8G8B8, big-endian in guest memory: A R G B.
			out[3 * x] = row[4 * x + 1];
			out[3 * x + 1] = row[4 * x + 2];
			out[3 * x + 2] = row[4 * x + 3];
		}
	}
}
