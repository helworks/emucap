// emucap producer integration for Xenia Canary (Xbox 360).
//
// build.sh copies this file into the Xenia work tree (src/xenia/app/emucap) and applies the hook
// edits: the command processor calls the swap hook after every XE_SWAP packet (the guest VdSwap,
// right after IssueSwap refreshed the guest output image), and the input system asks the pad hook
// for user 0 before it consults its drivers.
//
// In deterministic mode (apply-det-hooks.py, EMUCAP_XENIA_DETERMINISTIC, set by the wrapper) a
// guest thread that kicks the ring waits until the command processor has executed it, so at a
// swap boundary the kicking guest thread is blocked at a fixed point of its own execution and the
// frozen stop needs no thread suspension. The main thread parks before its first instruction for a
// controlled start. Outside deterministic mode a frozen stop suspends every guest thread the way
// Xenia's debugger pause does.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "emucap_xenia.h"

#include "emucap_producer.h"
#include "emucap_xenia_replay.h"
#include "emucap_xenia_digest.h"
#include "emucap_xenia_scheduler.h"
#include "xenia/gpu/command_processor.h"

#include "xenia/apu/audio_system.h"
#include "xenia/base/clock.h"
#include "xenia/base/mutex.h"
#include "xenia/cpu/ppc/ppc_context.h"
#include "xenia/cpu/thread_state.h"
#include "xenia/emulator.h"
#include "xenia/gpu/graphics_system.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xthread.h"
#include "xenia/memory.h"
#include "xenia/ui/presenter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#if __has_include("emucap_build_id.h")
#include "emucap_build_id.h"
#endif
#ifndef EMUCAP_BUILD_ID
#define EMUCAP_BUILD_ID "unknown"
#endif

namespace xe::kernel::xam { const int32_t* EmucapRtlRandomState(); }

namespace xe {
namespace gpu {
extern void (*g_emucap_swap_hook)();
}  // namespace gpu
namespace hid {
extern bool (*g_emucap_pad_hook)(uint32_t user_index, uint16_t* buttons);
}  // namespace hid
namespace kernel {
extern void (*g_emucap_thread_entry_hook)();
}  // namespace kernel
}  // namespace xe

namespace {

using emucap_producer::CpuState;
using emucap_producer::FrameImage;
using emucap_producer::Json;
using emucap_producer::Region;

struct Button { const char* name; uint16_t bit; };
// XINPUT_GAMEPAD button bits (hid/input.h).
const Button kButtons[] = {
	{"a", 0x1000}, {"b", 0x2000}, {"x", 0x4000}, {"y", 0x8000},
	{"up", 0x0001}, {"down", 0x0002}, {"left", 0x0004}, {"right", 0x0008},
	{"start", 0x0010}, {"back", 0x0020}, {"lb", 0x0100}, {"rb", 0x0200},
	{"ls", 0x0040}, {"rs", 0x0080}, {"guide", 0x0400},
};

std::atomic<uint16_t> g_pad_buttons{0};
std::atomic<bool> g_pad_engaged{false};

// ---- savestates by deterministic replay ------------------------------------------------------
//
// Save the input and memory mutation log up to the saved frame. load_state restarts Xenia
// (exec, same pid) in a fresh profile, replays these events at their frame boundaries and verifies
// guest memory, allocation metadata, registers and virtual time before completing the request.
// A replay divergence is an explicit failure; concurrent guest execution remains open work.
using emucap_xenia_replay::ReplayEvent;
using emucap_xenia_replay::decode_log;
using emucap_xenia_replay::encode_log;
std::mutex g_log_mutex;
std::vector<ReplayEvent> g_input_log;
uint64_t current_frame();

void log_input(uint16_t buttons) {
	const std::lock_guard<std::mutex> lock(g_log_mutex);
	g_input_log.push_back({current_frame(), 0, buttons, {}});
}

void log_write(uint8_t kind, uint32_t address, const uint8_t* data, size_t size) {
	if (!xe::Clock::emucap_deterministic()) return;
	const std::lock_guard<std::mutex> lock(g_log_mutex);
	g_input_log.push_back({current_frame(), kind, address, std::vector<uint8_t>(data, data + size)});
}

xe::Emulator* emulator() {
	auto* kernel = xe::kernel::kernel_state();
	return kernel ? kernel->emulator() : nullptr;
}

constexpr uint64_t kPhysicalSize = 512ull << 20;
constexpr uint32_t kPageSize = 4096;

bool virtual_range_readable(xe::Memory* memory, uint64_t address, size_t length, bool write) {
	if (length == 0 || address >= (1ull << 32) || length > (1ull << 32) - address) return false;
	const uint64_t first = address & ~uint64_t(kPageSize - 1);
	for (uint64_t page = first; page < address + length; page += kPageSize) {
		auto* heap = memory->LookupHeap((uint32_t)page);
		if (!heap) return false;
		uint32_t protect = 0;
		if (!heap->QueryProtect((uint32_t)page, &protect)) return false;
		if (!(protect & xe::kMemoryProtectRead)) return false;
		if (write && !(protect & xe::kMemoryProtectWrite)) return false;
	}
	return true;
}

// Check guest bytes, allocation/protection metadata, registers and virtual time. Physical RAM
// alone excludes Xenia's separate virtual/XEX backing. Host pointers and JIT scratch are excluded.
bool guest_digest(uint64_t& digest, std::string& error, const std::string& phase = "save") {
	auto* emu = emulator();
	if (!emu) { error = "the guest is not initialized"; return false; }
	auto* memory = emu->memory();
	emucap_xenia_replay::Digest hash;
	const char* trace_env = std::getenv("EMUCAP_DET_TRACE");
	const bool trace = trace_env && trace_env[0] && std::strcmp(trace_env, "0") != 0;
	uint64_t word_index = 0;
	auto word = [&](uint64_t value) {
		hash.word(value);
		if (trace) std::fprintf(stderr, "emucap-xenia-digest %s W %llu %016llx %016llx\n", phase.c_str(),
			(unsigned long long)word_index++, (unsigned long long)value, (unsigned long long)hash.value);
	};
	auto bytes = [&](const std::string& label, uint64_t address, const void* data, size_t size) {
		std::FILE* dump = nullptr;
		if (trace && trace_env[0] == '/') {
			const std::string path = std::string(trace_env) + "." + phase + "." + label + "." + std::to_string(address) + ".bin";
			dump = std::fopen(path.c_str(), "wb");
			if (!dump) { error = "cannot open replay validation trace"; return false; }
		}
		bool ok = hash.memory(data, size, error, dump);
		if (dump && std::fclose(dump) != 0) { error = "cannot close replay validation trace"; ok = false; }
		if (trace) std::fprintf(stderr, "emucap-xenia-digest %s M %s %016llx %zu %016llx\n", phase.c_str(), label.c_str(),
			(unsigned long long)address, size, (unsigned long long)hash.value);
		return ok;
	};
	if (!bytes("physical", 0, memory->TranslatePhysical(0), (size_t)kPhysicalSize)) return false;
	// Each alias has independent allocation/protection state even when bytes share backing.
	const uint32_t bases[] = {0u, 0x40000000u, 0x80000000u, 0x90000000u,
		0x7F000000u, 0xA0000000u, 0xC0000000u, 0xE0000000u};
	for (size_t i = 0; i < 9; i++) {
		auto* heap = i < 8 ? memory->LookupHeap(bases[i]) : memory->GetPhysicalHeap();
		if (!heap) { error = "guest heap is unavailable"; return false; }
		word(i);
		const uint32_t base = heap->heap_base();
		const uint64_t end = uint64_t(base) + heap->heap_size();
		for (uint64_t address = base; address < end;) {
			xe::HeapAllocationInfo info{};
			if (!heap->QueryRegionInfo((uint32_t)address, &info) || info.region_size == 0) {
				error = "cannot inspect a guest memory region";
				return false;
			}
			const size_t size = (size_t)std::min<uint64_t>(info.region_size, end - address);
			word(address); word(size); word(info.state); word(info.protect);
			word(info.allocation_base); word(info.allocation_size); word(info.allocation_protect);
			// Physical backing was hashed above; all committed VM bytes matter, including NOACCESS.
			if (i < 4 && (info.state & xe::kMemoryAllocationCommit))
				if (!bytes("vm", address, memory->TranslateVirtual((uint32_t)address), size)) return false;
			address += size;
		}
	}
	auto threads = emu->kernel_state()->object_table()->GetObjectsByType<xe::kernel::XThread>(
		xe::kernel::XObject::Type::Thread);
	std::sort(threads.begin(), threads.end(), [](const auto& a, const auto& b) {
		return a->thread_id() < b->thread_id();
	});
	for (const auto& thread : threads) {
		if (!thread->is_guest_thread() || !thread->thread_state()) continue;
		const auto* context = thread->thread_state()->context();
		if (!context) continue;
		word(thread->thread_id());
		const std::string label = "thread-" + std::to_string(thread->thread_id());
		if (!bytes(label + "-r", 0, context->r, sizeof(context->r)) || !bytes(label + "-f", 0, context->f, sizeof(context->f)) ||
			!bytes(label + "-v", 0, context->v, sizeof(context->v)) || !bytes(label + "-vscr", 0, &context->vscr_vec, sizeof(context->vscr_vec))) return false;
		word(context->lr); word(context->ctr); word(context->msr); word(context->cr());
		word(context->fpscr.value); word(context->vrsave); word(context->vscr_sat);
		word(context->xer_ca); word(context->xer_ov); word(context->xer_so);
		word(context->reserved_val);
	}
	word(xe::Clock::QueryGuestTickCount());
	word(xe::Clock::guest_tick_frequency());
	word(xe::Clock::guest_system_time_base());
	word(g_pad_buttons.load());
	// Continuation checks include hidden logical dispatch/RNG/GPU state too.
	try {
		for(uint64_t value:emucap_xenia::Scheduler::Global().SemanticWords())word(value);
	} catch(const std::logic_error& unavailable) {
		error=std::string("scheduler witness unavailable: ")+unavailable.what();
		return false;
	}
	auto* gpu=emu->graphics_system();
	if(!gpu || !gpu->command_processor()){error="guest GPU state is unavailable";return false;}
	word(0x58454e4750550001ull);
	word(xe::gpu::RegisterFile::kRegisterCount);
	for(uint32_t i=0;i<xe::gpu::RegisterFile::kRegisterCount;++i)word(gpu->register_file()->values[i]);
	for(uint64_t value:gpu->command_processor()->EmucapSemanticWords())word(value);
	for(size_t i=0;i<128;++i)word(uint32_t(xe::kernel::xam::EmucapRtlRandomState()[i]));

	digest = hash.value;
	return true;
}

class XeniaBackend : public emucap_producer::Backend {
public:
	explicit XeniaBackend(std::string content) : content_(std::move(content)) {
		// Guest physical memory (512 MiB, big-endian contents as the guest sees them). Xenia maps
		// it in full, so every offset is readable without touching guest page state.
		regions_.push_back({"main", kPhysicalSize, true, true,
			[](uint64_t a, uint8_t* out, size_t n) {
				auto* emu = emulator();
				if (!emu || n == 0 || a >= kPhysicalSize || n > kPhysicalSize - a) return false;
				std::memcpy(out, emu->memory()->TranslatePhysical((uint32_t)a), n);
				return true;
			},
			[](uint64_t a, const uint8_t* in, size_t n) {
				auto* emu = emulator();
				if (!emu || n == 0 || a >= kPhysicalSize || n > kPhysicalSize - a) return false;
				// Prepare the complete journal event before the non-throwing byte copy.
				log_write(1, (uint32_t)a, in, n);
				std::memcpy(emu->memory()->TranslatePhysical((uint32_t)a), in, n);
				return true;
			}});
		// The title's 32-bit virtual address space; reads and writes need committed pages with
		// the matching protection.
		regions_.push_back({"vm", 1ull << 32, true, false,
			[](uint64_t a, uint8_t* out, size_t n) {
				auto* emu = emulator();
				if (!emu || !virtual_range_readable(emu->memory(), a, n, false)) return false;
				std::memcpy(out, emu->memory()->TranslateVirtual((uint32_t)a), n);
				return true;
			},
			[](uint64_t a, const uint8_t* in, size_t n) {
				auto* emu = emulator();
				if (!emu || !virtual_range_readable(emu->memory(), a, n, true)) return false;
				log_write(2, (uint32_t)a, in, n);
				std::memcpy(emu->memory()->TranslateVirtual((uint32_t)a), in, n);
				return true;
			}});
	}

	std::string system() const override { return "x360"; }
	std::string adapter() const override { return "xenia"; }
	std::string build() const override { return EMUCAP_BUILD_ID; }
	std::string content_path() const override { return content_; }
	std::vector<Region>& regions() override { return regions_; }
	std::vector<std::string> button_names() const override {
		std::vector<std::string> names;
		for (const auto& b : kButtons) names.push_back(b.name);
		return names;
	}
	void set_buttons(uint64_t mask) override {
		uint16_t bits = 0;
		for (size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++)
			if (mask & (1ull << i)) bits |= kButtons[i].bit;
		// Allocate/publish the replay event before the noexcept device store. If
		// journal growth throws, the failed input must leave the old pad intact.
		const uint16_t previous = g_pad_buttons.load();
		if (xe::Clock::emucap_deterministic() && previous != bits) log_input(bits);
		g_pad_buttons.store(bits);
	}
	void cpu_state(std::vector<CpuState>& out) override {
		out.clear();
		CpuState s;
		s.cpu_id = "main_thread";
		s.aliases = {"main", "cpu", "ppu"};
		auto* kernel = xe::kernel::kernel_state();
		if (kernel) {
			auto threads = kernel->object_table()->GetObjectsByType<xe::kernel::XThread>(
				xe::kernel::XObject::Type::Thread);
			uint64_t guest_threads = 0;
			for (auto& thread : threads) {
				if (!thread->is_guest_thread()) continue;
				guest_threads++;
				if (!thread->main_thread() || !thread->thread_state()) continue;
				const auto* ctx = thread->thread_state()->context();
				if (!ctx) continue;
				for (int i = 0; i < 32; i++) s.registers.emplace_back("cpu.r" + std::to_string(i), ctx->r[i]);
				s.registers.emplace_back("cpu.lr", ctx->lr);
				s.registers.emplace_back("cpu.ctr", ctx->ctr);
				s.registers.emplace_back("thread.id", (uint64_t)thread->thread_id());
			}
			s.registers.emplace_back("kernel.guest_threads", guest_threads);
		}
		out.push_back(std::move(s));
	}
	// Deterministic mode: savestates are input logs replayed from the controlled start (see
	// above). Otherwise unavailable: Xenia's own savestates step guest threads to safe points with
	// the stack walker, which is unimplemented on POSIX.
	bool supports_state() const override { return xe::Clock::emucap_deterministic(); }
	bool save_state(std::vector<uint8_t>& out, std::string& error) override {
		if (!xe::Clock::emucap_deterministic()) {
			error = "Xenia savestates need the deterministic mode on Linux";
			return false;
		}
		uint64_t digest = 0;
		if (!guest_digest(digest, error)) return false;
		const std::lock_guard<std::mutex> lock(g_log_mutex);
		out = encode_log(current_frame(), digest, g_input_log);
		return true;
	}
	bool load_state(const std::vector<uint8_t>&, std::string& error) override {
		error = "Xenia loads states by restarting (restart_for_load)";
		return false;
	}
	bool restarts_to_load() const override { return xe::Clock::emucap_deterministic(); }
	bool restart_for_load(const std::vector<uint8_t>& payload, uint64_t frame, std::string& error) override {
		std::vector<ReplayEvent> check;
		uint64_t saved_frame = 0, digest = 0;
		if (!decode_log(payload, saved_frame, digest, check, error)) return false;
		if (saved_frame != frame) { error = "savestate frame does not match its replay"; return false; }
		const char* wrapper = std::getenv("EMUCAP_XENIA_WRAPPER");
		const char* base = std::getenv("EMUCAP_XENIA_BASE_HOME");
		if (!wrapper || !wrapper[0] || !base || !base[0]) { error = "Xenia restart wrapper is not configured"; return false; }
		// POSIX environment updates may invalidate pointers returned by getenv.
		const std::string executable(wrapper), base_home(base), content(content_);
		const char* count = std::getenv("EMUCAP_XENIA_RESTARTS");
		const unsigned restarts = (count ? (unsigned)std::strtoul(count, nullptr, 10) : 0u) + 1;
		std::string home;
		if (!emucap_xenia_replay::restart_profile(base_home, restarts, home, error)) return false;
		const std::string path = home + "/state.replay";
		if (!emucap_producer::write_file_atomic(path, payload, error)) return false;
		const std::vector<std::pair<const char*, std::string>> updates{
			{"EMUCAP_XENIA_REPLAY", path},
			{"EMUCAP_XENIA_RESTARTS", std::to_string(restarts)},
			{"EMUCAP_GENERATION_HOME", home}};
		std::vector<std::optional<std::string>> previous;
		for (const auto& update : updates) {
			const char* value = std::getenv(update.first);
			previous.push_back(value ? std::optional<std::string>(value) : std::nullopt);
		}
		auto rollback = [&] {
			bool restored = true;
			for (size_t i = 0; i < updates.size(); ++i) {
				const int result = previous[i] ? setenv(updates[i].first, previous[i]->c_str(), 1)
					: unsetenv(updates[i].first);
				restored = result == 0 && restored;
			}
			if (!restored) error += "; failed to restore restart environment";
		};
		for (const auto& update : updates) {
			if (setenv(update.first, update.second.c_str(), 1) != 0) {
				error = std::string("cannot configure restart environment: ") + std::strerror(errno);
				rollback();
				return false;
			}
		}
		std::fflush(stderr);
		execl(executable.c_str(), executable.c_str(), "--rom", content.c_str(), (char*)nullptr);
		error = std::string("exec failed: ") + std::strerror(errno);
		rollback();
		return false;
	}
	bool capture(FrameImage& image, std::string& error) override {
		auto* emu = emulator();
		auto* graphics = emu ? emu->graphics_system() : nullptr;
		auto* presenter = graphics ? graphics->presenter() : nullptr;
		if (!presenter) { error = "Xenia has no presenter (no display window)"; return false; }
		xe::ui::RawImage raw;
		if (!presenter->CaptureGuestOutput(raw) || raw.width == 0 || raw.height == 0) {
			error = "no guest frame has been presented yet";
			return false;
		}
		image.width = (int)raw.width;
		image.height = (int)raw.height;
		image.rgb.resize((size_t)raw.width * raw.height * 3);
		for (uint32_t y = 0; y < raw.height; y++) {
			const uint8_t* src = raw.data.data() + raw.stride * y;
			uint8_t* dst = &image.rgb[(size_t)y * raw.width * 3];
			for (uint32_t x = 0; x < raw.width; x++) {
				dst[x * 3 + 0] = src[x * 4 + 0];
				dst[x * 3 + 1] = src[x * 4 + 1];
				dst[x * 3 + 2] = src[x * 4 + 2];
			}
		}
		return true;
	}
	// The controlled start parks the main thread before its first guest instruction; it needs the
	// deterministic mode, in which nothing else runs guest code before then.
	bool controlled_start() const override { return xe::Clock::emucap_deterministic(); }
	// Deterministic mode: the guest thread that kicked the ring is blocked until the command
	// processor (the calling thread, parked at the swap) finishes, and at the controlled start the
	// main thread is the parked thread itself, so there is nothing to suspend.
	//
	// Otherwise stop every guest thread the way Emulator::Pause() does, without pausing the
	// command processor or the audio system (its Pause() waits for the audio worker, which can
	// itself be waiting on a guest thread). Audio worker threads that run guest callbacks are
	// guest-suspendable threads and stop with the rest.
	void halt() override {
		if (xe::Clock::emucap_deterministic()) return;
		auto* emu = emulator();
		if (!emu || !suspended_.empty()) return;
		auto* kernel = emu->kernel_state();
		// Hold the global critical region so no thread is suspended inside it. A guest thread can
		// hold it briefly; the stop waits for it with no time limit, so a frozen stop always
		// suspends every guest thread (never a partial stop).
		auto lock = xe::global_critical_region::TryAcquire();
		while (!lock.owns_lock()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			lock = xe::global_critical_region::TryAcquire();
		}
		auto threads = kernel->object_table()->GetObjectsByType<xe::kernel::XThread>(
			xe::kernel::XObject::Type::Thread);
		auto* current = xe::kernel::XThread::IsInThread() ? xe::kernel::XThread::GetCurrentThread() : nullptr;
		for (auto& thread : threads) {
			if (thread.get() == current || !thread->can_debugger_suspend() || !thread->is_running()) continue;
			if (thread->thread() && thread->thread()->Suspend(nullptr)) suspended_.push_back(thread);
		}
	}
	void unhalt() override {
		for (auto& thread : suspended_)
			if (thread->thread()) thread->thread()->Resume(nullptr);
		suspended_.clear();
	}
	std::vector<std::string> active_exceptions() const override {
		std::vector<std::string> exceptions = {"xenia.execution.instruction-step-absent", "xenia.input-hold.port-zero-only"};
		if (xe::Clock::emucap_deterministic()) exceptions.push_back("xenia.state-load.external-media");
		return exceptions;
	}
	void extend_hello(Json& hello) const override {
		Json notes = Json::object();
		if (xe::Clock::emucap_deterministic()) {
			notes.set("frames", Json("step counts guest VdSwap packets executed by the command processor; guest time is emulated (mftb, KeQuery*, sleeps, 1/60 s per swap) and the guest waits for the command processor at every ring kick"));
			notes.set("frozen", Json("a frozen stop parks the command processor at the swap while the kicking guest thread waits for it; a controlled start parks the main thread before its first instruction"));
			notes.set("determinism", Json("emulated guest time and synchronized ring submissions; general scheduling of guest threads and asynchronous devices remains open, and replay validation rejects divergent state"));
		} else {
			notes.set("frames", Json("step counts guest VdSwap packets executed by the command processor; guest threads run on host threads between them, so frame contents are not repeatable"));
			notes.set("frozen", Json("a frozen stop parks the command processor at the swap and suspends every guest thread (Xenia's debugger pause)"));
		}
		notes.set("savestates", Json("deterministic replay logs: inputs and physical/virtual memory writes; restart in a fresh profile and validate guest memory, allocation metadata, registers and guest time before completing load"));
		notes.set("screenshot", Json("guest output image of the last swap (Vulkan presenter capture)"));
		notes.set("input", Json("XInput gamepad, user 0; Xenia's own input drivers are bypassed for user 0"));
		notes.set("memory", Json("main = guest physical memory (512 MiB), vm = title virtual address space"));
		hello.set("capability_notes", notes);
	}

private:
	std::string content_;
	std::vector<Region> regions_;
	std::vector<xe::kernel::object_ref<xe::kernel::XThread>> suspended_;
};

std::unique_ptr<XeniaBackend> g_backend;
std::unique_ptr<emucap_producer::Producer> g_producer;

// Replay after restart_for_load: the logged inputs, the next one to apply and the frame the
// session resumes at. The transport adopts the connection before replay and completes at entry.
std::vector<ReplayEvent> g_replay;
size_t g_replay_next = 0;
uint64_t g_replay_frame = 0;
uint64_t g_replay_target = 0;
uint64_t g_replay_digest = 0;
bool g_replaying = false;
// Frames counted by the producer, or by the replay before the producer starts.
uint64_t current_frame() { return g_replaying ? g_replay_frame : (g_producer ? g_producer->frame() : 0); }

void apply_replay_inputs() {
	while (g_replay_next < g_replay.size() && g_replay[g_replay_next].frame <= g_replay_frame) {
		const auto& event = g_replay[g_replay_next++];
		if (event.kind == 0) {
			g_pad_buttons.store((uint16_t)event.value);
			continue;
		}
		auto* emu = emulator();
		bool valid = emu != nullptr;
		if (valid && event.kind == 1) {
			valid = uint64_t(event.value) + event.data.size() <= kPhysicalSize;
			if (valid) std::memcpy(emu->memory()->TranslatePhysical(event.value), event.data.data(), event.data.size());
		} else if (valid && event.kind == 2) {
			valid = virtual_range_readable(emu->memory(), event.value, event.data.size(), true);
			if (valid) std::memcpy(emu->memory()->TranslateVirtual(event.value), event.data.data(), event.data.size());
		} else {
			valid = false;
		}
		if (!valid) {
			std::fprintf(stderr, "emucap-xenia: cannot apply replay event %zu at frame %llu\n",
				g_replay_next - 1, (unsigned long long)g_replay_frame);
			std::fflush(stderr);
			std::_Exit(70);
		}
	}
}

// The restarted guest reached the saved frame but is not the saved state. Answer the pending
// load_state with an explicit error and keep the session: the guest stays frozen at that frame in
// the replayed state (the replay of the saved input log), which later saves describe truthfully.
void reject_replay(uint64_t digest, const std::string& error) {
	const size_t unapplied = g_replay.size() - g_replay_next;
	char text[512];
	if (!error.empty()) {
		std::snprintf(text, sizeof text,
			"replay diverged at frame %llu: the replayed guest could not be digested (%s); the saved state records digest %016llx",
			(unsigned long long)g_replay_frame, error.c_str(), (unsigned long long)g_replay_digest);
	} else if (unapplied != 0) {
		std::snprintf(text, sizeof text,
			"replay diverged at frame %llu: %zu logged input events lie after the saved frame; guest digest %016llx, the saved state records %016llx",
			(unsigned long long)g_replay_frame, unapplied, (unsigned long long)digest,
			(unsigned long long)g_replay_digest);
	} else {
		std::snprintf(text, sizeof text,
			"replay diverged at frame %llu: guest digest %016llx, the saved state records %016llx",
			(unsigned long long)g_replay_frame, (unsigned long long)digest, (unsigned long long)g_replay_digest);
	}
	const std::string message = std::string(text) + "; the load is rejected and the guest stays frozen at frame "
		+ std::to_string((unsigned long long)g_replay_frame) + " in the replayed state, not the saved one";
	std::fprintf(stderr, "emucap-xenia: %s\n", message.c_str());
	std::fflush(stderr);
	if (!g_producer->reject_handoff("state_replay_diverged", message)) {
		std::fprintf(stderr, "emucap-xenia: no pending load_state to reject\n");
		std::fflush(stderr);
		std::_Exit(70);
	}
}

void finish_replay() {
	uint64_t digest = 0;
	std::string error;
	const bool digested = guest_digest(digest, error, "replay");
	if (!digested && error.empty()) error = "guest digest failed";
	if (!digested || g_replay_next != g_replay.size() || digest != g_replay_digest)
		reject_replay(digest, digested ? std::string() : error);
	uint64_t held = 0;
	const uint16_t buttons = g_pad_buttons.load();
	for (size_t i = 0; i < sizeof(kButtons) / sizeof(kButtons[0]); i++)
		if (buttons & kButtons[i].bit) held |= 1ull << i;
	g_producer->restore_input_override(held);
	g_replaying = false;
	if (!g_producer->start()) {
		std::fprintf(stderr, "emucap-xenia: producer did not start after replay\n");
		return;
	}
	g_producer->entry();
}

void swap_hook() {
	if (g_replaying) {
		g_replay_frame++;
		apply_replay_inputs();
		if (g_replay_frame == g_replay_target) finish_replay();
		return;
	}
	if (g_producer) g_producer->boundary();
}

void thread_entry_hook() {
	if (g_replaying) {
		// Memory exists here, matching the original controlled start. Static initialization
		// happens before guest memory exists, so frame-zero writes cannot run there.
		apply_replay_inputs();
		if (g_replay_target == 0) finish_replay();
		return;
	}
	if (g_producer) g_producer->entry();
}

bool pad_hook(uint32_t user_index, uint16_t* buttons) {
	if (!g_pad_engaged.load() || user_index != 0) return false;
	*buttons = g_pad_buttons.load();
	return true;
}

// Connect at process start so launch readiness does not wait for the first swap; requests other
// than hello/status/get_rom_info wait for the first frame boundary.
struct AutoStart {
	AutoStart() {
		if (!std::getenv("EMUCAP_PORT")) return;
		const char* content = std::getenv("EMUCAP_CONTENT");
		g_backend = std::make_unique<XeniaBackend>(content ? content : "");
		g_producer = std::make_unique<emucap_producer::Producer>(*g_backend);
		g_producer->read_handoff();
		const char* replay = std::getenv("EMUCAP_XENIA_REPLAY");
		if (g_producer->handoff_pending() && replay && xe::Clock::emucap_deterministic()) {
			// Restarted by load_state: replay the logged inputs from the controlled start up to the
			// saved frame; the transport starts early for keepalives and completes at entry().
			std::vector<uint8_t> payload;
			std::string error;
			if (!emucap_producer::read_file(replay, payload, error)
				|| !decode_log(payload, g_replay_target, g_replay_digest, g_replay, error)
				|| g_replay_target != g_producer->handoff_frame()) {
				std::fprintf(stderr, "emucap-xenia: %s\n", error.c_str());
				std::_Exit(70);
			}
			unsetenv("EMUCAP_XENIA_REPLAY");
			g_replaying = true;
			g_input_log = g_replay;
			g_pad_engaged = true;
			xe::gpu::g_emucap_swap_hook = swap_hook;
			xe::kernel::g_emucap_thread_entry_hook = thread_entry_hook;
			xe::hid::g_emucap_pad_hook = pad_hook;
			// Keep load_state alive on the adopted connection throughout the replay. The
			// producer answers it only after finish_replay() enters the restored boundary.
			if (!g_producer->start()) {
				std::fprintf(stderr, "emucap-xenia: cannot start the producer for restart replay\n");
				std::_Exit(70);
			}
			return;
		}
		if (!g_producer->start()) {
			g_producer.reset();
			g_backend.reset();
			return;
		}
		g_pad_engaged = true;
		xe::gpu::g_emucap_swap_hook = swap_hook;
		xe::kernel::g_emucap_thread_entry_hook = thread_entry_hook;
		xe::hid::g_emucap_pad_hook = pad_hook;
	}
} g_autostart;

}  // namespace

bool emucap_xenia_active() { return g_producer != nullptr; }
