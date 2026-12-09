// emucap producer integration for Cemu (Wii U).
//
// build.sh copies this file into the Cemu work tree (src/Cafe) and applies the hook patch. The frame
// boundary is the TV buffer swap on the GPU thread; the OpenGL renderer reads the TV frame back
// before each swap, and VPADRead reports the held buttons. In the deterministic mode
// (emucap_cemu_det.cpp) the GPU runs in lockstep with the CPU, so parking the GPU thread at the swap
// stops the whole machine; without it a frozen stop is best effort (the PPC threads block on GX2
// shortly after).
//
// Savestates (deterministic mode only) are input logs: a launch with start_frozen and the same
// inputs at the same frames is bit-identical, so a state is the frame it was taken at plus every
// input change and memory write the producer applied since the controlled start, and digests of
// guest memory and saved PPC contexts/cycles. load_state restarts Cemu with the Control connection (restart_for_load): the new
// process boots from scratch in a fresh profile, re-applies the log at the logged frames, checks
// both digests at the saved frame and parks there. General device/event determinism remains open.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Common/precompiled.h"
#include "emucap_cemu.h"
#include "emucap_cemu_det.h"
#include "emucap_cemu_replay.h"
#include "emucap_cemu_cpu.h"

#include "emucap_producer.h"

#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"

#include <atomic>
#include <algorithm>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <memory>
#include <new>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#if __has_include("emucap_build_id.h")
#include "emucap_build_id.h"
#endif
#ifndef EMUCAP_BUILD_ID
#define EMUCAP_BUILD_ID "unknown"
#endif

std::atomic<bool> g_emucap_vpad_active{false};
std::atomic<uint32_t> g_emucap_vpad_hold{0};

namespace {

using emucap_producer::CpuState;
using emucap_producer::FrameImage;
using emucap_producer::Json;
using emucap_producer::Region;

struct Button { const char* name; uint32_t bit; };
// VPAD hold bits (Wii U GamePad).
const Button kButtons[] = {
	{"a", 0x8000}, {"b", 0x4000}, {"x", 0x2000}, {"y", 0x1000},
	{"left", 0x0800}, {"right", 0x0400}, {"up", 0x0200}, {"down", 0x0100},
	{"zl", 0x0080}, {"zr", 0x0040}, {"l", 0x0020}, {"r", 0x0010},
	{"plus", 0x0008}, {"minus", 0x0004},
};

std::mutex g_frame_mutex;
FrameImage g_frame;

std::mutex g_cpu_mutex;
emucap_cemu_cpu::Registers g_cpu_registers;
// Written/read only by the single deterministic CPU scheduler.
uint32_t g_last_thread = 0;

std::unique_ptr<emucap_producer::Producer> g_producer;

// ---- input log ------------------------------------------------------------------------------

// One input the producer applied at a frame boundary (frame = boundaries passed so far; 0 is the
// controlled start).
using emucap_cemu_replay::LoggedInput;
using emucap_cemu_replay::decode_log;
using emucap_cemu_replay::encode_log;

std::vector<LoggedInput> g_log;
// Boundaries passed in this process (the replay counts them before the producer starts).
uint64_t g_frames = 0;
// Restart replay state: active until the saved frame is reached.
bool g_replaying = false;
uint64_t g_replay_frame = 0;
uint64_t g_replay_digest = 0;
uint64_t g_replay_cpu_digest = 0;
size_t g_replay_next = 0;

uint64_t current_frame() { return g_frames; }

uint64_t cpu_digest() {
	const std::lock_guard<std::mutex> lock(g_cpu_mutex);
	return emucap_cemu_cpu::digest(g_cpu_registers);
}

bool write_guest(uint32_t address, const uint8_t* data, size_t size) {
	if (size == 0 || (uint64_t)address + size > (1ull << 32)) return false;
	if (!memory_isAddressRangeAccessible((MPTR)address, (uint32)size)) return false;
	std::memcpy(memory_getPointerFromVirtualOffset(address), data, size);
	return true;
}

bool apply(const LoggedInput& input) {
	if (input.kind == 0) {
		g_emucap_vpad_hold = input.value;
		return true;
	}
	return input.kind == 1 && write_guest(input.value, input.data.data(), input.data.size());
}

constexpr uint32_t kMem1Base = 0xF4000000u, kMem1Size = 0x02000000u;  // 32 MiB
constexpr uint32_t kMem2Base = 0x10000000u, kMem2Size = 0x40000000u;  // 1 GiB

// A read-only window over [base, base + size) of the guest effective address space, addressed
// from 0. The whole requested span must be mapped; no partial or zero-filled reads.
Region fixed_window(const char* name, uint32_t base, uint32_t size) {
	auto read = [base, size](uint64_t a, uint8_t* out, size_t n) {
		if (n == 0 || a >= size || n > size - a) return false;
		const uint32_t va = base + (uint32_t)a;
		if (!memory_isAddressRangeAccessible((MPTR)va, (uint32)n)) return false;
		std::memcpy(out, memory_getPointerFromVirtualOffset(va), n);
		return true;
	};
	return {name, size, false, true, read, nullptr};
}

// Guest memory digest (FNV-1a over 64-bit words of every accessible MiB of MEM2 and MEM1).
uint64_t guest_digest() {
	uint64_t h = 1469598103934665603ull;
	const struct { uint32_t base; uint32_t size; } ranges[] = {{0x10000000u, 0x40000000u}, {0xF4000000u, 0x02000000u}};
	for (const auto& r : ranges) {
		for (uint64_t a = r.base; a < (uint64_t)r.base + r.size; a += 0x100000) {
			if (!memory_isAddressRangeAccessible((MPTR)a, 0x100000)) continue;
			const uint64_t* p = (const uint64_t*)memory_getPointerFromVirtualOffset((uint32_t)a);
			h ^= a;
			h *= 1099511628211ull;
			for (size_t i = 0; i < 0x100000 / 8; i++) {
				h ^= p[i];
				h *= 1099511628211ull;
			}
		}
	}
	return h;
}

class CemuBackend : public emucap_producer::Backend {
public:
	explicit CemuBackend(std::string content) : content_(std::move(content)) {
		auto read = [](uint64_t a, uint8_t* out, size_t n) {
			if (n == 0 || a + n > (1ull << 32)) return false;
			if (!memory_isAddressRangeAccessible((MPTR)a, (uint32)n)) return false;
			std::memcpy(out, memory_getPointerFromVirtualOffset((uint32)a), n);
			return true;
		};
		auto write = [](uint64_t a, const uint8_t* in, size_t n) {
			if (n == 0 || a + n > (1ull << 32)) return false;
			const bool journal = emucap_det_enabled();
			if (journal) {
				try {
					LoggedInput e;
					e.frame = current_frame();
					e.kind = 1;
					e.value = (uint32_t)a;
					e.data.assign(in, in + n);
					g_log.push_back(std::move(e));
				} catch (const std::bad_alloc& allocation) {
					std::fprintf(stderr, "[emucap] cannot prepare replay memory write: %s\n", allocation.what());
					errno = ENOMEM;
					return false;
				}
			}
			// This owner serializes the callback. write_guest validates the complete
			// mapped span before memcpy; every false return precedes any byte effect.
			if (!write_guest((uint32_t)a, in, n)) {
				if (journal) g_log.pop_back();
				return false;
			}
			return true;
		};
		// The Wii U guest effective address space (MEM2 at 0x10000000.., MEM1 at 0xF4000000..).
		regions_.push_back({"vm", 1ull << 32, true, false, read, write});
		// Fixed batch windows for the full-memory state digest: MEM1 and MEM2, the same ranges the
		// restart-replay digest covers (guest_digest). Cemu maps both in full for the running title
		// (memory_mapForCurrentTitle) before the controlled start and never remaps them while it
		// runs, so every offset is readable at every frozen stop; a read of an unmapped range
		// still fails instead of returning zeros. Only in the deterministic mode, where a frozen
		// stop is one global boundary (the GPU parked at the swap, the CPU scheduler waiting).
		// Read-only: writes go through "vm", which journals them for restart replay.
		if (emucap_det_enabled()) {
			regions_.push_back(fixed_window("mem1", kMem1Base, kMem1Size));
			regions_.push_back(fixed_window("mem2", kMem2Base, kMem2Size));
		}
	}

	std::string system() const override { return "wiiu"; }
	std::string adapter() const override { return "cemu"; }
	std::string build() const override { return EMUCAP_BUILD_ID; }
	std::string content_path() const override { return content_; }
	std::vector<Region>& regions() override { return regions_; }
	std::vector<std::string> button_names() const override {
		std::vector<std::string> names;
		for (const auto& b : kButtons) names.push_back(b.name);
		return names;
	}
	void set_buttons(uint64_t mask) override {
		uint32_t bits = 0;
		for (size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++)
			if (mask & (1ull << i)) bits |= kButtons[i].bit;
		if (emucap_det_enabled() && bits != g_emucap_vpad_hold.load()) {
			LoggedInput e;
			e.frame = current_frame();
			e.kind = 0;
			e.value = bits;
			g_log.push_back(std::move(e));
		}
		g_emucap_vpad_hold = bits;
	}
	void cpu_state(std::vector<CpuState>& out) override {
		out.clear();
		CpuState s;
		s.cpu_id = "ppc";
		s.aliases = {"main", "cpu"};
		{
			const std::lock_guard<std::mutex> lock(g_cpu_mutex);
			s.registers = g_cpu_registers;
		}
		out.push_back(std::move(s));
	}
	bool supports_state() const override { return emucap_det_enabled(); }
	bool save_state(std::vector<uint8_t>& out, std::string& error) override {
		if (!emucap_det_enabled()) { error = "Cemu savestates need the deterministic mode"; return false; }
		out = encode_log(current_frame(), guest_digest(), g_log, cpu_digest());
		return true;
	}
	bool load_state(const std::vector<uint8_t>&, std::string& error) override {
		error = "Cemu loads savestates by restarting (restart_for_load)";
		return false;
	}
	bool restarts_to_load() const override { return emucap_det_enabled(); }
	bool restart_for_load(const std::vector<uint8_t>& payload, uint64_t frame, std::string& error) override {
		uint64_t logged_frame = 0, digest = 0;
		std::vector<LoggedInput> log;
		if (!decode_log(payload, logged_frame, digest, log, error)) return false;
		if (logged_frame != frame) { error = "savestate frame does not match its input log"; return false; }
		const char* wrapper_env = std::getenv("EMUCAP_CEMU_WRAPPER");
		const char* base_env = std::getenv("EMUCAP_CEMU_BASE_HOME");
		if (!wrapper_env || !wrapper_env[0] || !base_env || !base_env[0]) { error = "EMUCAP_CEMU_WRAPPER/EMUCAP_CEMU_BASE_HOME are not set"; return false; }
		// getenv storage must not be retained across the environment changes below.
		const std::string wrapper(wrapper_env), base(base_env);
		struct SavedEnvironment { const char* name; bool present; std::string value; };
		auto snapshot = [](const char* name) {
			const char* value = std::getenv(name);
			return SavedEnvironment{name, value != nullptr, value ? value : ""};
		};
		const SavedEnvironment saved[] = {snapshot("EMUCAP_CEMU_REPLAY"),
			snapshot("EMUCAP_CEMU_RESTARTS"), snapshot("EMUCAP_GENERATION_HOME")};
		auto restore_environment = [&]() {
			bool restored = true;
			for (const auto& entry : saved) {
				const int result = entry.present ? setenv(entry.name, entry.value.c_str(), 1) : unsetenv(entry.name);
				if (result != 0) restored = false;
			}
			return restored;
		};
		const char* restarts_text = std::getenv("EMUCAP_CEMU_RESTARTS");
		const unsigned restarts = (restarts_text ? (unsigned)std::strtoul(restarts_text, nullptr, 10) : 0u) + 1;
		// A fresh profile per restart: the guest may have written to the old one (save data).
		const std::string restart_count = std::to_string(restarts);
		const std::string home = base + "/restart-" + restart_count;
		if (mkdir(home.c_str(), 0755) != 0) {
			const int create_error = errno;
			error = std::string("cannot create fresh Cemu restart profile: ") + std::strerror(create_error);
			return false;
		}
		// Keep the journal and writer temporary inside the exclusively created profile.
		// A sibling may be an existing operator checkpoint and must not be replaced.
		const std::string replay = home + "/restart.replay";
		std::string write_error;
		if (!emucap_producer::write_file_atomic(replay, payload, write_error)) { error = write_error; return false; }
		if (setenv("EMUCAP_CEMU_REPLAY", replay.c_str(), 1) != 0
			|| setenv("EMUCAP_CEMU_RESTARTS", restart_count.c_str(), 1) != 0
			|| setenv("EMUCAP_GENERATION_HOME", home.c_str(), 1) != 0) {
			const int environment_error = errno;
			const bool restored = restore_environment();
			error = std::string("cannot prepare Cemu restart environment: ") + std::strerror(environment_error);
			if (!restored) error += "; environment rollback failed";
			return false;
		}
		std::fflush(stderr);
		execl(wrapper.c_str(), wrapper.c_str(), "--rom", content_.c_str(), (char*)nullptr);
		const int exec_error = errno;
		const bool restored = restore_environment();
		error = std::string("Cemu restart exec failed: ") + std::strerror(exec_error);
		if (!restored) error += "; environment rollback failed";
		return false;
	}
	bool capture(FrameImage& image, std::string& error) override {
		const std::lock_guard<std::mutex> lock(g_frame_mutex);
		if (g_frame.rgb.empty()) { error = "no TV frame has been presented yet"; return false; }
		image = g_frame;
		return true;
	}
	// Deterministic mode parks before the first guest instruction (emucap_cemu_entry).
	bool controlled_start() const override { return emucap_det_enabled(); }
	std::vector<std::string> active_exceptions() const override {
		if (emucap_det_enabled())
			return {"cemu.execution.instruction-step-absent", "cemu.input-hold.port-zero-only", "cemu.state-load.external-media"};
		return {"cemu.execution.instruction-step-absent", "cemu.input-hold.port-zero-only"};
	}
	void extend_hello(Json& hello) const override {
		Json notes = Json::object();
		notes.set("frames", Json("step counts TV buffer swaps on the GPU thread"));
		if (emucap_det_enabled())
			notes.set("frozen", Json("the GPU parks at the swap while the single CPU scheduler waits for its turn to end; IOSU requests settle before scheduler GPU turns; independent device callbacks are not fully covered"));
		else
			notes.set("frozen", Json("best effort: the GPU thread parks at the swap and PPC threads block on GX2 shortly after; Cemu has no emulator-wide pause"));
		if (emucap_det_enabled()) {
			notes.set("determinism", Json("single-core interpreter, guest time from executed instructions, GPU and IOSU in lockstep with the CPU, fixed RTC and account seed"));
			notes.set("savestates", Json("v2 input logs: load_state restarts Cemu, replays inputs and memory writes to the saved frame, then requires full accessible MEM1/MEM2 and canonical PPC context/cycle digests to match; v1 payloads are rejected"));
			notes.set("cpu", Json("saved Cafe usermode PPC contexts sorted by guest thread address; the default bank is the last yielded thread, or the lowest address at entry; paired FP registers are raw bits; no host pointers or JIT scratch"));
			notes.set("determinism_limits", Json("IOSU kernel/legacy services publish in logical FIFO order; unowned or delayed external replies and unsupported waits fail explicitly. Profile is offline: network/NFC insertion rejected, host sensors neutral, WPAD/microphone unavailable. Fixed media required; broader hardware/title repeatability remains unproven beyond fixture-specific evidence"));
		} else {
			notes.set("savestates", Json("only in the deterministic mode"));
		}
		if (emucap_det_enabled())
			notes.set("memory_batch", Json("read_memory_batch windows mem1 (32 MiB at 0xF4000000) and mem2 (1 GiB at 0x10000000), read-only, mapped in full for the whole run; other guest areas (code/RPL loader, FG bucket, tiling aperture, shared, overlay, locked caches) are only in vm, which is not a batch window"));
		notes.set("screenshot", Json("TV output read back from the OpenGL renderer before the swap"));
		notes.set("input", Json("Wii U GamePad (VPAD channel 0)"));
		hello.set("capability_notes", notes);
	}

private:
	std::string content_;
	std::vector<Region> regions_;
};

std::unique_ptr<CemuBackend> g_backend;

// Re-apply the logged inputs of the frame just reached; at the saved frame check the digest, start
// the producer on the handed-over connection and park there.
void replay_reached(uint64_t frame) {
	while (g_replay_next < g_log.size() && g_log[g_replay_next].frame == frame) {
		if (!apply(g_log[g_replay_next++])) {
			std::fprintf(stderr, "[emucap] restart replay cannot apply event %zu at frame %llu\n",
				g_replay_next - 1, (unsigned long long)frame);
			std::fflush(stderr);
			std::_Exit(70);
		}
	}
	if (frame != g_replay_frame) return;
	if (g_replay_next != g_log.size()) {
		std::fprintf(stderr, "[emucap] restart replay did not consume all saved events\n");
		std::fflush(stderr);
		std::_Exit(70);
	}
	g_replaying = false;
	const uint64_t digest = guest_digest();
	if (digest != g_replay_digest) {
		std::fprintf(stderr, "[emucap] restart replay diverged: guest memory digest %016llx at frame %llu, the savestate has %016llx\n",
			(unsigned long long)digest, (unsigned long long)frame, (unsigned long long)g_replay_digest);
		std::fflush(stderr);
		_exit(70);
	}
	const uint64_t ppc = cpu_digest();
	if (ppc != g_replay_cpu_digest) {
		std::fprintf(stderr, "[emucap] restart replay diverged: PPC context/cycle digest %016llx at frame %llu, the savestate has %016llx\n",
			(unsigned long long)ppc, (unsigned long long)frame, (unsigned long long)g_replay_cpu_digest);
		std::fflush(stderr);
		_exit(70);
	}
	uint64_t held = 0;
	const uint32_t buttons = g_emucap_vpad_hold.load();
	for (size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++)
		if (buttons & kButtons[i].bit) held |= 1ull << i;
	g_producer->restore_input_override(held);
	g_producer->start();
	g_producer->entry();
}

// Connect at process start so launch readiness does not wait for the first TV frame; requests
// other than hello/status/get_rom_info wait for the first frame boundary. A process restarted by
// load_state starts the adopted transport before replay, then parks at the saved frame.
struct AutoStart {
	AutoStart() {
		if (!std::getenv("EMUCAP_PORT")) return;
		const char* content = std::getenv("EMUCAP_CONTENT");
		g_backend = std::make_unique<CemuBackend>(content ? content : "");
		g_producer = std::make_unique<emucap_producer::Producer>(*g_backend);
		const char* replay = std::getenv("EMUCAP_CEMU_REPLAY");
		if (replay && replay[0] && emucap_det_enabled()) {
			g_producer->read_handoff();
			std::vector<uint8_t> payload;
			std::string error;
			if (!g_producer->handoff_pending() || !emucap_producer::read_file(replay, payload, error)
				|| !decode_log(payload, g_replay_frame, g_replay_digest, g_log, error, &g_replay_cpu_digest)) {
				std::fprintf(stderr, "[emucap] cannot restart from %s: %s\n", replay, error.c_str());
				std::fflush(stderr);
				_exit(70);
			}
			unsetenv("EMUCAP_CEMU_REPLAY");
			g_replaying = true;
			g_emucap_vpad_active = true;
			// Adopt the connection before replay so serve_handoff() can keep the pending load
			// alive. It sends the terminal reply only when entry() parks at the saved frame.
			if (!g_producer->start()) {
				std::fprintf(stderr, "[emucap] cannot start the producer for restart replay\n");
				std::_Exit(70);
			}
			return;
		}
		if (!g_producer->start()) {
			g_producer.reset();
			g_backend.reset();
			return;
		}
		g_emucap_vpad_active = true;
	}
} g_autostart;

}  // namespace

void emucap_cemu_tv_swap(int width, int height, const uint8_t* rgb_bottom_up) {
	if (!g_producer) return;
	// Deterministic mode: only swaps inside a GPU turn are guest frames (not the empty frames the
	// GPU thread presents on its own before GX2Init).
	if (emucap_det_enabled() && !emucap_det_gpu_in_turn()) return;
	if (rgb_bottom_up && width > 0 && height > 0) {
		const std::lock_guard<std::mutex> lock(g_frame_mutex);
		g_frame.width = width;
		g_frame.height = height;
		g_frame.rgb.resize((size_t)width * height * 3);
		for (int y = 0; y < height; y++)
			std::memcpy(&g_frame.rgb[(size_t)y * width * 3], rgb_bottom_up + (size_t)(height - 1 - y) * width * 3, (size_t)width * 3);
	}
	g_frames++;
	if (emucap_det_enabled())
		emucap_det_trace_frame(g_frames);
	if (g_replaying) {
		replay_reached(g_frames);
		return;
	}
	g_producer->boundary();
}

bool emucap_cemu_active() { return g_producer != nullptr; }

void emucap_cemu_note_thread(uint32_t address) { g_last_thread = address; }

void emucap_cemu_publish_cpu() {
	if (!g_producer || !emucap_det_enabled()) return;
	// __OSCheckSystemEvents runs on the idle fiber, where the interpreter TLS
	// pointer is null. __OSStoreThread has already saved the actual PPC registers.
	// Other CPU-side GPU waits can occur inside HLE; overlay that live bank below.
	const bool locked = __OSHasSchedulerLock();
	if (!locked) __OSLockScheduler();
	std::vector<uint32_t> threads(activeThread, activeThread + activeThreadCount);
	std::sort(threads.begin(), threads.end());
	emucap_cemu_cpu::Registers regs;
	auto* live = PPCInterpreter_getCurrentInstance();
	auto* live_thread = coreinit::OSGetCurrentThread();
	uint32_t primary = live_thread ? memory_getVirtualOffsetFromPointer(live_thread) : g_last_thread;
	if (!std::binary_search(threads.begin(), threads.end(), primary))
		primary = threads.empty() ? 0 : threads.front();
	regs.emplace_back("cpu.thread", primary);
	regs.emplace_back("cpu.thread_count", threads.size());
	regs.emplace_back("cpu.cycles", emucap_det_cycles());
	regs.emplace_back("cpu.instructions", g_emucap_det_instructions);
	regs.emplace_back("cpu.dec_cycle_start", ppcMainThreadDECCycleStart);
	regs.emplace_back("cpu.dec_cycle_value", ppcMainThreadDECCycleValue);
	regs.emplace_back("cpu.time_base", emucap_det_cycles() / 20);
	for (const uint32_t address : threads) {
		const auto* thread = reinterpret_cast<const OSThread_t*>(memory_getPointerFromVirtualOffset(address));
		auto bank = emucap_cemu_cpu::decode_context(thread->context);
		if (live && thread == live_thread) {
			// Snapshot the running fiber too: its saved context predates this HLE.
			OSContext_t context = thread->context;
			context.srr0 = live->instructionPointer;
			context.cr = 0;
			for (unsigned i = 0; i < 32; ++i) {
				context.gpr[i] = emucap_cemu_cpu::swap32(live->gpr[i]);
				context.cr |= uint32_t(live->cr[i] != 0) << (31 - i);
				context.fp_ps0[i] = live->fpr[i].fp0int;
				context.fp_ps1[i] = live->fpr[i].fp1int;
			}
			context.lr = emucap_cemu_cpu::swap32(live->spr.LR);
			context.ctr = live->spr.CTR;
			context.xer = PPCInterpreter_getXER(live);
			context.upir = live->spr.UPIR;
			context.fpscr.fpscr = live->fpscr;
			for (unsigned i = 0; i < 8; ++i) context.gqr[i] = live->spr.UGQR[i];
			bank = emucap_cemu_cpu::decode_context(context);
		}
		const std::string prefix = "cpu.thread." + std::to_string(address) + ".";
		for (const auto& r : bank) {
			regs.emplace_back(prefix + r.first, r.second);
			if (address == primary) regs.emplace_back("cpu." + r.first, r.second);
		}
	}
	if (!locked) __OSUnlockScheduler();
	const std::lock_guard<std::mutex> lock(g_cpu_mutex);
	g_cpu_registers = std::move(regs);
}

void emucap_cemu_entry() {
	if (!g_producer) return;
	emucap_det_ios_register_cpu();
	emucap_det_ios_settle();
	emucap_cemu_publish_cpu();
	if (g_replaying) {
		replay_reached(0);
		return;
	}
	g_producer->entry();
}
