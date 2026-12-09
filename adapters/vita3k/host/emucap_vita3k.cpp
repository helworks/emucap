// emucap producer integration for Vita3K's SDL frontend.
//
// build.sh copies this file into the Vita3K work tree (sdl-frontend) and applies the hook patches:
// the display vblank thread calls emucap_vita3k_vblank() once per emulated vblank, FrameHost reads
// back the presented OpenGL frame before each swap, and the controller module honours the held
// emucap buttons. A frozen stop parks the vblank thread and pauses every guest kernel thread.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "emucap_vita3k.h"

#include "emucap_producer.h"
#include "emucap_vita_replay.h"
#include "emucap_vita_memory.h"
#include <util/emucap_vita_scheduler.h>

#include <emuenv/state.h>
#include <kernel/state.h>
#include <mem/functions.h>
#include <mem/state.h>
#include <mem/ptr.h>
#include <cpu/functions.h>
#include <display/state.h>
#include <renderer/state.h>

#include <SDL3/SDL_video.h>

#include <atomic>
#include <cstring>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <filesystem>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdio>
#include <cerrno>
#include <fstream>
#include <sstream>
#include <optional>
#include <type_traits>

#if __has_include("emucap_build_id.h")
#include "emucap_build_id.h"
#endif
#ifndef EMUCAP_BUILD_ID
#define EMUCAP_BUILD_ID "unknown"
#endif

// Defined by the hook patches in the controller and display modules.
extern std::atomic<bool> g_emucap_ctrl_engaged;
extern std::atomic<uint32_t> g_emucap_ctrl_buttons;
extern void (*g_emucap_vblank_hook)();
extern void (*g_emucap_entry_hook)();
extern void (*g_emucap_render_begin_hook)();
extern void (*g_emucap_render_capture_hook)(renderer::State&, DisplayState&);

namespace {

using emucap_producer::CpuState;
using emucap_producer::FrameImage;
using emucap_producer::Json;
using emucap_producer::Region;

struct Button { const char* name; uint32_t bit; };
// SceCtrl button bits (ctrl/ctrl.h).
const Button kButtons[] = {
	{"cross", 0x4000}, {"circle", 0x2000}, {"square", 0x8000}, {"triangle", 0x1000},
	{"select", 0x0001}, {"start", 0x0008}, {"up", 0x0010}, {"right", 0x0020},
	{"down", 0x0040}, {"left", 0x0080}, {"l", 0x0400}, {"r", 0x0800},
};

std::mutex g_frame_mutex;
FrameImage g_frame;
std::atomic<uint64_t> g_presented{0};
std::condition_variable g_frame_cv;
uint64_t g_capture_request = 0, g_capture_complete = 0;
thread_local uint64_t g_capture_ticket = 0;
EmuEnvState* g_emuenv = nullptr;

using ReadPixels = void (*)(int, int, int, int, unsigned, unsigned, void*);
using PixelStore = void (*)(unsigned, int);
using ReadBuffer = void (*)(unsigned);

using emucap_vita_replay::Event;
static_assert(std::is_nothrow_move_constructible_v<Event>);
std::vector<Event> g_journal;
uint64_t g_frames=0, g_restore_frame=0, g_restore_witness=0;
size_t g_restore_next=0;
bool g_replaying=false;
bool replay_enabled() {
    const char* enabled=std::getenv("EMUCAP_VITA3K_REPLAY_EXPERIMENTAL");
    return emucap_vita::scheduler().enabled() && enabled && *enabled=='1';
}
uint64_t witness(EmuEnvState &emuenv) {
    const char* diagnostic=std::getenv("EMUCAP_VITA3K_WITNESS_DIR");
    const char* restarts=std::getenv("EMUCAP_VITA3K_RESTARTS");
    const std::string label=std::string(g_replaying ? "replay-" : "save-")+(restarts ? restarts : "0");
    Json diagnostic_json=Json::object(), diagnostic_blocks=Json::array(), diagnostic_cpu=Json::array();
    auto hex=[](uint64_t value) { std::ostringstream stream; stream<<std::hex<<value; return stream.str(); };
    auto fnv=[](uint64_t &value,const void* data,size_t size) {
        const auto *p=static_cast<const uint8_t*>(data);
        for(size_t i=0;i<size;++i) { value^=p[i]; value*=1099511628211ULL; }
    };
    uint64_t h=1469598103934665603ULL;
    auto bytes=[&](const void* data,size_t count) {
        const auto* p=static_cast<const uint8_t*>(data);
        for(size_t i=0;i<count;++i) { h^=p[i]; h*=1099511628211ULL; }
    };
    const auto clock=emucap_vita::scheduler().now_us(); bytes(&clock,sizeof clock);
    const auto buttons=g_emucap_ctrl_buttons.load(); bytes(&buttons,sizeof buttons);
    constexpr size_t guest_page=4096; // mem.cpp's STANDARD_PAGE_SIZE
    emucap_vita::allocated_ram(emuenv.mem.alloc_table.get(),(1ULL<<32)/guest_page,
        guest_page,emuenv.mem.host_page_size,[&](uint64_t base,uint64_t size) {
            bytes(&base,sizeof base); bytes(&size,sizeof size);
            uint64_t block_hash=1469598103934665603ULL;
            std::ofstream dump;
            std::string dump_name="ram-"+label+"-"+hex(base)+".bin";
            if(diagnostic) dump.open(std::filesystem::path(diagnostic)/dump_name,std::ios::binary);
            // Page-table mappings may redirect a subset of an allocation to external memory.
            for(uint64_t offset=0;offset<size;offset+=guest_page) {
                const auto count=std::min<uint64_t>(guest_page,size-offset);
                const auto *data=Ptr<uint8_t>(Address(base+offset)).get(emuenv.mem);
                bytes(data,count); fnv(block_hash,data,count);
                if(diagnostic) dump.write(reinterpret_cast<const char*>(data),count);
            }
            if(diagnostic) {
                Json block=Json::object();
                block.set("address",Json((unsigned long long)base)); block.set("size",Json((unsigned long long)size));
                block.set("fnv",Json(hex(block_hash))); block.set("file",Json(dump_name));
                diagnostic_blocks.push(block);
            }
        });
    diagnostic_json.set("after_ram",Json(hex(h)));
    {
        std::lock_guard lock(emuenv.kernel.mutex);
        for(auto &[id,thread]:emuenv.kernel.threads) {
            if(!thread || !thread->cpu) continue;
            bytes(&id,sizeof id);
            const auto ctx=save_context(*thread->cpu);
            bytes(ctx.cpu_registers.data(),sizeof(ctx.cpu_registers));
            bytes(ctx.fpu_registers.data(),sizeof(ctx.fpu_registers));
            bytes(&ctx.cpsr,sizeof ctx.cpsr); bytes(&ctx.fpscr,sizeof ctx.fpscr);
            const auto urw=read_tpidrurw(*thread->cpu), uro=read_tpidruro(*thread->cpu);
            bytes(&urw,sizeof urw); bytes(&uro,sizeof uro);
            if(diagnostic) {
                Json item=Json::object(), gprs=Json::array(), fpu=Json::array();
                for(auto value:ctx.cpu_registers) gprs.push(Json((unsigned long long)value));
                for(auto value:ctx.fpu_registers) { uint32_t raw; std::memcpy(&raw,&value,sizeof raw); fpu.push(Json((unsigned long long)raw)); }
                item.set("id",Json(id)); item.set("gprs",gprs); item.set("vfp",fpu);
                item.set("cpsr",Json((unsigned long long)ctx.cpsr)); item.set("fpscr",Json((unsigned long long)ctx.fpscr));
                item.set("tpidrurw",Json((unsigned long long)urw)); item.set("tpidruro",Json((unsigned long long)uro));
                diagnostic_cpu.push(item);
            }
        }
    }
    diagnostic_json.set("after_cpu",Json(hex(h)));
    std::lock_guard lock(g_frame_mutex);
    bytes(&g_frame.width,sizeof g_frame.width); bytes(&g_frame.height,sizeof g_frame.height);
    bytes(g_frame.rgb.data(),g_frame.rgb.size());
    if(diagnostic) {
        diagnostic_json.set("clock_us",Json((unsigned long long)clock));
        diagnostic_json.set("buttons",Json((unsigned long long)buttons));
        diagnostic_json.set("blocks",diagnostic_blocks); diagnostic_json.set("cpu",diagnostic_cpu);
        diagnostic_json.set("width",Json(g_frame.width)); diagnostic_json.set("height",Json(g_frame.height));
        diagnostic_json.set("image_sha256",Json(emucap_producer::sha256_hex(g_frame.rgb.data(),g_frame.rgb.size())));
        diagnostic_json.set("witness",Json(hex(h)));
        std::ofstream out(std::filesystem::path(diagnostic)/("witness-"+label+".json"));
        out<<diagnostic_json.dump();
    }
    return h;
}
bool valid_guest_range(EmuEnvState &emuenv,uint64_t address,uint64_t size) {
    return emucap_vita::valid_ram_range(address,size,emuenv.mem.host_page_size,
        [&](uint32_t begin,uint32_t end) { return is_valid_addr_range(emuenv.mem,begin,end); });
}
bool apply_event(const Event &event) {
    if(event.kind==0) { g_emucap_ctrl_buttons.store(event.address); return true; }
    if(!valid_guest_range(*g_emuenv,event.address,event.data.size())) return false;
    std::memcpy(Ptr<uint8_t>(event.address).get(g_emuenv->mem),event.data.data(),event.data.size());
    g_emuenv->kernel.invalidate_jit_cache(event.address,event.data.size());
    return true;
}
void replay_reached();

class VitaBackend : public emucap_producer::Backend {
public:
	VitaBackend(EmuEnvState& emuenv, std::string content) : emuenv_(emuenv), content_(std::move(content)) {
		// The PS Vita user address space. Reads and writes are limited to allocated pages.
		regions_.push_back({"user", 1ull << 32, true, false,
			[this](uint64_t a, uint8_t* out, size_t n) {
				if (!valid_guest_range(emuenv_,a,n)) return false;
				std::memcpy(out, Ptr<uint8_t>((Address)a).get(emuenv_.mem), n);
				return true;
			},
			[this](uint64_t a, const uint8_t* in, size_t n) {
				if (!valid_guest_range(emuenv_,a,n)) return false;
                // Prepare all journal allocations without publishing an event or guest bytes.
                std::optional<Event> pending;
                if (replay_enabled() && !g_replaying) {
                    pending.emplace(Event{g_frames,1,uint32_t(a),std::vector<uint8_t>(in,in+n)});
                    g_journal.reserve(g_journal.size()+1);
                }
                const bool controlled=emucap_vita::scheduler().enabled();
                // Under the retained controlled turn no CPU can execute here. Invalidation
                // may allocate/throw: do it before RAM changes, retaining partial cache marks.
                if (controlled) {
                    emuenv_.kernel.invalidate_jit_cache(Address(a),n);
                }
                std::memcpy(Ptr<uint8_t>((Address)a).get(emuenv_.mem), in, n);
                // Preserve the original Native order in the explicit uncontrolled profile.
                if (!controlled) {
                    emuenv_.kernel.invalidate_jit_cache(Address(a),n);
                }
                // Capacity is reserved and Event has a nonthrowing move: commit cannot allocate.
                if (pending) g_journal.push_back(std::move(*pending));
                return true;
			}});
	}

	std::string system() const override { return "psvita"; }
	std::string adapter() const override { return "vita3k"; }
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
		if (replay_enabled() && !g_replaying && bits!=g_emucap_ctrl_buttons.load())
            g_journal.push_back({g_frames,0,bits,{}});
        g_emucap_ctrl_buttons.store(bits);
		g_emucap_ctrl_engaged.store(emucap_vita::scheduler().enabled() || mask != 0);
	}
	void cpu_state(std::vector<CpuState>& out) override {
		out.clear();
		CpuState s;
		s.cpu_id = "main_thread";
		s.aliases = {"main", "cpu"};
		const std::lock_guard<std::mutex> lock(emuenv_.kernel.mutex);
        for (const auto &[id,thread] : emuenv_.kernel.threads) {
            if (!thread || !thread->cpu) continue;
            const auto ctx=save_context(*thread->cpu);
            const std::string prefix="thread."+std::to_string(id)+".";
            for (size_t i=0;i<ctx.cpu_registers.size();++i)
                s.registers.emplace_back(prefix+"r"+std::to_string(i),ctx.cpu_registers[i]);
            for (size_t i=0;i<ctx.fpu_registers.size();++i) {
                uint32_t bits; std::memcpy(&bits,&ctx.fpu_registers[i],sizeof bits);
                s.registers.emplace_back(prefix+"vfp"+std::to_string(i),bits);
            }
            s.registers.emplace_back(prefix+"cpsr",ctx.cpsr);
            s.registers.emplace_back(prefix+"fpscr",ctx.fpscr);
            s.registers.emplace_back(prefix+"tpidrurw",read_tpidrurw(*thread->cpu));
            s.registers.emplace_back(prefix+"tpidruro",read_tpidruro(*thread->cpu));
            if (id==emuenv_.kernel.threads.begin()->first) {
                for (int i=0;i<13;++i) s.registers.emplace_back("cpu.r"+std::to_string(i),ctx.cpu_registers[i]);
                s.registers.emplace_back("cpu.sp",ctx.get_sp());
                s.registers.emplace_back("cpu.lr",ctx.get_lr());
                s.registers.emplace_back("cpu.pc",ctx.get_pc());
                s.registers.emplace_back("thread.id",id);
            }
        }
		s.registers.emplace_back("scheduler.virtual_us", emucap_vita::scheduler().now_us());
		s.registers.emplace_back("kernel.threads", (uint64_t)emuenv_.kernel.threads.size());
		out.push_back(std::move(s));
	}
	bool supports_state() const override { return replay_enabled(); }
    bool save_state(std::vector<uint8_t>& out, std::string& error) override {
        if (!replay_enabled()) { error="Vita3K replay remains experimental and disabled"; return false; }
        out=emucap_vita_replay::encode(g_frames,witness(emuenv_),g_journal);
        return true;
    }
    bool load_state(const std::vector<uint8_t>&, std::string& error) override {
        error="Vita3K restores by process restart and validated replay"; return false;
    }
    bool restarts_to_load() const override { return replay_enabled(); }
    bool restart_for_load(const std::vector<uint8_t>& data,uint64_t frame,std::string& error) override {
        uint64_t recorded_frame=0,digest=0; std::vector<Event> events;
        if(!emucap_vita_replay::decode(data,recorded_frame,digest,events,error)) return false;
        if(recorded_frame!=frame) { error="Vita3K replay frame mismatch"; return false; }
        const char* wrapper_env=std::getenv("EMUCAP_VITA3K_WRAPPER");
        const char* base_env=std::getenv("EMUCAP_VITA3K_BASE_HOME");
        if(!wrapper_env || !*wrapper_env || !base_env || !*base_env) {
            error="Vita3K replay requires wrapper and base profile"; return false;
        }
        // Environment updates must not invalidate the values used by this restart.
        const std::string wrapper(wrapper_env), base(base_env);
        struct SavedEnvironment { const char* name; bool present; std::string value; };
        auto snapshot=[](const char* name) {
            const char* value=std::getenv(name);
            return SavedEnvironment{name,value!=nullptr,value ? value : ""};
        };
        const SavedEnvironment saved[]={snapshot("EMUCAP_VITA3K_REPLAY"),
            snapshot("EMUCAP_VITA3K_RESTARTS"),snapshot("EMUCAP_GENERATION_HOME")};
        auto restore_environment=[&]() {
            bool restored=true;
            for(const auto& entry:saved) {
                const int result=entry.present ? setenv(entry.name,entry.value.c_str(),1)
                    : unsetenv(entry.name);
                if(result!=0) restored=false;
            }
            return restored;
        };
        const unsigned count=(saved[1].present ? std::strtoul(saved[1].value.c_str(),nullptr,10) : 0)+1;
        const std::string restart_count=std::to_string(count);
        const std::string home=base+"/restart-"+restart_count;
        if(::mkdir(home.c_str(),0755)!=0) {
            const int create_error=errno;
            error=std::string("cannot create fresh Vita3K restart profile: ")+std::strerror(create_error);
            return false;
        }
        // Both the journal and its writer temporary stay inside the exclusive profile.
        // A sibling may be an existing operator checkpoint and must not be replaced.
        const std::string replay=home+"/restart.replay";
        if(!emucap_producer::write_file_atomic(replay,data,error)) return false;
        if(setenv("EMUCAP_VITA3K_REPLAY",replay.c_str(),1)!=0
            || setenv("EMUCAP_VITA3K_RESTARTS",restart_count.c_str(),1)!=0
            || setenv("EMUCAP_GENERATION_HOME",home.c_str(),1)!=0) {
            const int environment_error=errno;
            const bool restored=restore_environment();
            error=std::string("cannot prepare Vita3K restart environment: ")+std::strerror(environment_error);
            if(!restored) error+="; environment rollback failed";
            return false;
        }
        execl(wrapper.c_str(),wrapper.c_str(),"--rom",content_.c_str(),static_cast<char*>(nullptr));
        const int exec_error=errno;
        const bool restored=restore_environment();
        error=std::string("Vita3K restart exec failed: ")+std::strerror(exec_error);
        if(!restored) error+="; environment rollback failed";
        return false;
    }
	bool capture(FrameImage& image, std::string& error) override {
		const std::lock_guard<std::mutex> lock(g_frame_mutex);
		if (g_frame.rgb.empty()) { error = "no frame has been presented yet"; return false; }
		image = g_frame;
		return true;
	}
	bool controlled_start() const override { return emucap_vita::scheduler().enabled(); }
	void halt() override { emuenv_.kernel.pause_threads(); }
	void unhalt() override { emuenv_.kernel.resume_threads(); }
	std::vector<std::string> active_exceptions() const override {
		return {"vita3k.execution.instruction-step-absent", "vita3k.input-hold.port-zero-only"};
	}
	// Fixed batch windows for the full-memory state digest, declared by the operator for the
	// running title. Called once by emucap_vita3k_start before the producer starts, so hello
	// and status advertise the same windows from the first reply, also in a restart-replay
	// process (it inherits the environment). Only under the controlled scheduler, where a
	// frozen stop is one global boundary. A window read fails unless every page of the span
	// is allocated: no partial or zero-filled reads.
	void declare_batch_windows() {
		if (emucap_vita::scheduler().enabled()
			&& emucap_vita::parse_windows(std::getenv("EMUCAP_VITA3K_BATCH_WINDOWS"),
				emuenv_.mem.host_page_size, windows_, batch_error_)) {
			for (const auto& w : windows_) {
				char name[16];
				std::snprintf(name, sizeof name, "ram_%08x", w.base);
				regions_.push_back({name, w.size, false, true,
					[this, w](uint64_t a, uint8_t* out, size_t n) {
						return emucap_vita::read_window(w, a, out, n, emuenv_.mem.host_page_size,
							[&](uint32_t begin, uint32_t end) { return is_valid_addr_range(emuenv_.mem, begin, end); },
							[&](uint32_t address) { return Ptr<uint8_t>(Address(address)).get(emuenv_.mem); });
					},
					nullptr});
			}
		}
	}
	void extend_hello(Json& hello) const override {
		Json notes = Json::object();
		notes.set("frames", Json(emucap_vita::scheduler().enabled() ? "experimental virtual vblank scheduler; full replay determinism requires runtime verification" : "host-paced vblank; frame contents are not repeatable"));
		notes.set("frozen", Json("a frozen stop parks the vblank thread and pauses every guest kernel thread"));
		notes.set("savestates", Json(replay_enabled() ? "experimental restart replay; load validates allocated RAM, all ARM/VFP/TLS contexts, virtual time, held inputs and image before success" : "disabled pending runtime replay verification"));
		if (!batch_error_.empty())
			notes.set("memory_batch", Json("no batch windows: invalid EMUCAP_VITA3K_BATCH_WINDOWS: " + batch_error_));
		else if (!windows_.empty())
			notes.set("memory_batch", Json("read_memory_batch windows ram_<base> are fixed guest ranges declared for this title (EMUCAP_VITA3K_BATCH_WINDOWS); a read fails while any page of the span is unallocated; guest memory outside them is not in the batch digest"));
		else
			notes.set("memory_batch", Json(emucap_vita::scheduler().enabled() ? "no batch windows declared (EMUCAP_VITA3K_BATCH_WINDOWS): Vita allocations change during play" : "batch reads need the controlled scheduler"));
		notes.set("screenshot", Json("last presented OpenGL frame (960x544 window)"));
		hello.set("capability_notes", notes);
	}

private:
	EmuEnvState& emuenv_;
	std::string content_;
	std::vector<Region> regions_;
	std::vector<emucap_vita::Window> windows_;
	std::string batch_error_;
};

std::unique_ptr<VitaBackend> g_backend;
std::unique_ptr<emucap_producer::Producer> g_producer;

void replay_reached() {
    while(g_restore_next<g_journal.size() && g_journal[g_restore_next].frame==g_frames) {
        if(!apply_event(g_journal[g_restore_next++])) {
            std::fprintf(stderr,"[emucap] Vita replay cannot apply event at frame %llu\n",(unsigned long long)g_frames);
            std::fflush(stderr); std::_Exit(70);
        }
    }
    if(g_frames!=g_restore_frame) return;
    if(g_restore_next!=g_journal.size() || witness(*g_emuenv)!=g_restore_witness) {
        std::fprintf(stderr,"[emucap] Vita replay diverged at frame %llu; RAM/CPU/image witness mismatch\n",(unsigned long long)g_frames);
        std::fflush(stderr); std::_Exit(70);
    }
    g_replaying=false;
    uint64_t held=0;
    for(size_t i=0;i<sizeof(kButtons)/sizeof(kButtons[0]);++i)
        if(g_emucap_ctrl_buttons.load() & kButtons[i].bit) held|=1ULL<<i;
    g_producer->restore_input_override(held);
    g_producer->entry();
}

}  // namespace

void emucap_vita3k_entry() {
	if (!g_producer || !emucap_vita::scheduler().enabled()) return;
	auto &s = emucap_vita::scheduler();
	s.ready(-2, -2);
	s.enter(-2);
	if (g_replaying) replay_reached(); else g_producer->entry();
	s.retire(-2);
	s.leave(-2);
}

void emucap_vita3k_render_begin() {
    std::lock_guard lock(g_frame_mutex);
    g_capture_ticket = g_capture_request;
}

// Called on the native render thread after queue submission. Vulkan does not use
// FrameHost::swap_buffers(), so its completed surface needs its own readback.
void emucap_vita3k_capture_vulkan(renderer::State& state, DisplayState& display) {
    if (!g_producer || state.current_backend != renderer::Backend::Vulkan) return;
    bool has_guest_framebuffer;
    {
        const std::lock_guard<std::mutex> lock(display.display_info_mutex);
        has_guest_framebuffer = static_cast<bool>(display.next_rendered_frame.base);
    }
    if (!has_guest_framebuffer) {
        // A boot vblank can precede sceDisplaySetFrameBuf. The completed render
        // attempt must release its fence so the guest can create that first
        // framebuffer. It has not presented an image: preserve both the real
        // image cache and g_presented rather than publishing a synthetic frame.
        const std::lock_guard<std::mutex> lock(g_frame_mutex);
        g_capture_complete = std::max(g_capture_complete, g_capture_ticket);
        g_frame_cv.notify_all();
        return;
    }
    uint32_t width = 0, height = 0;
    const auto pixels = state.dump_frame(display, width, height);
    if (!width || !height || width > 4096 || height > 4096
        || pixels.size() != static_cast<size_t>(width) * height) return;
    std::vector<uint8_t> rgb(pixels.size() * 3);
    const auto* rgba = reinterpret_cast<const uint8_t*>(pixels.data());
    for (size_t i = 0; i < pixels.size(); ++i)
        std::memcpy(rgb.data() + i * 3, rgba + i * 4, 3);
    const std::lock_guard<std::mutex> lock(g_frame_mutex);
    g_frame.width = width;
    g_frame.height = height;
    g_frame.rgb.swap(rgb);
    ++g_presented;
    g_capture_complete = std::max(g_capture_complete, g_capture_ticket);
    g_frame_cv.notify_all();
}

void emucap_vita3k_start(EmuEnvState& emuenv) {
	if (g_producer) return;
    g_emuenv = &emuenv;
    if (emucap_vita::scheduler().enabled()) g_emucap_ctrl_engaged.store(true);
	const char* content = std::getenv("EMUCAP_CONTENT");
	g_backend = std::make_unique<VitaBackend>(emuenv, content ? content : "");
	g_backend->declare_batch_windows();
	g_producer = std::make_unique<emucap_producer::Producer>(*g_backend);
    const char* replay=std::getenv("EMUCAP_VITA3K_REPLAY");
    if(replay && *replay && replay_enabled()) {
        std::vector<uint8_t> data; std::string error;
        g_producer->read_handoff();
        if(!g_producer->handoff_pending() || !emucap_producer::read_file(replay,data,error)
            || !emucap_vita_replay::decode(data,g_restore_frame,g_restore_witness,g_journal,error)
            || g_restore_frame!=g_producer->handoff_frame()) {
            std::fprintf(stderr,"[emucap] invalid Vita replay: %s\n",error.c_str());
            std::fflush(stderr); std::_Exit(70);
        }
        unsetenv("EMUCAP_VITA3K_REPLAY");
        g_replaying=true;
    }
	if (!g_producer->start()) {
		g_producer.reset();
		g_backend.reset();
		return;
	}
	g_emucap_vblank_hook = emucap_vita3k_vblank;
	g_emucap_entry_hook = emucap_vita3k_entry;
	g_emucap_render_begin_hook = emucap_vita3k_render_begin;
	g_emucap_render_capture_hook = emucap_vita3k_capture_vulkan;
}

void emucap_vita3k_stop() {
	g_emucap_vblank_hook = nullptr;
	g_emucap_entry_hook = nullptr;
	g_emucap_render_begin_hook = nullptr;
	g_emucap_render_capture_hook = nullptr;
	if (g_producer) g_producer->stop();
}

void emucap_vita3k_vblank() {
    if (!g_producer) return;
    if (emucap_vita::scheduler().enabled() && g_emuenv) {
        // Request a completed render of the frozen guest framebuffer. The render-begin hook
        // tags the resulting readback, so a swap already underway cannot acknowledge it.
        emucap_vita::NativeFence render_fence(-1);
        std::unique_lock lock(g_frame_mutex);
        const auto ticket = ++g_capture_request;
        g_emuenv->renderer->should_display = true;
        g_emuenv->renderer->async_flip_requested.store(true);
        g_frame_cv.wait(lock,[&] { return g_capture_complete >= ticket; });
    }
    ++g_frames;
    if (g_replaying) replay_reached(); else g_producer->boundary();
}

void emucap_vita3k_capture(SDL_Window* window) {
	if (!g_producer || !window) return;
	static ReadPixels read_pixels = reinterpret_cast<ReadPixels>(SDL_GL_GetProcAddress("glReadPixels"));
	static PixelStore pixel_store = reinterpret_cast<PixelStore>(SDL_GL_GetProcAddress("glPixelStorei"));
	static ReadBuffer read_buffer = reinterpret_cast<ReadBuffer>(SDL_GL_GetProcAddress("glReadBuffer"));
	if (!read_pixels || !pixel_store) return;
	int w = 0, h = 0;
	if (!SDL_GetWindowSizeInPixels(window, &w, &h) || w <= 0 || h <= 0) return;
	std::vector<uint8_t> flipped((size_t)w * h * 3);
	if (read_buffer) read_buffer(0x0405 /* GL_BACK */);
	pixel_store(0x0D05 /* GL_PACK_ALIGNMENT */, 1);
	read_pixels(0, 0, w, h, 0x1907 /* GL_RGB */, 0x1401 /* GL_UNSIGNED_BYTE */, flipped.data());
	// Swaps without a new guest frame (pause overlay ticks) present an empty back buffer; keep
	// the last frame that has content. Vita3K's screen renderer already flips the image, so the
	// readback rows are top-down.
	bool any = false;
	for (size_t i = 0; i < flipped.size() && !any; i += 97) any = flipped[i] != 0;
	if (!any && !emucap_vita::scheduler().enabled()) return;
	const std::lock_guard<std::mutex> lock(g_frame_mutex);
	g_frame.width = w;
	g_frame.height = h;
	g_frame.rgb.swap(flipped);
	g_presented++;
	g_capture_complete = std::max(g_capture_complete, g_capture_ticket);
	g_frame_cv.notify_all();
}
