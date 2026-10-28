"""Development native hooks layered on prepared lifecycle sources in a separate tree.

Never run against the active cached checkout during milestone review. All replacements
are checked before writing any input. Native HLE waits/time hooks remain required.
"""
from pathlib import Path

HEADER = '#include "Emu/emucap/native_scheduler.h"\n'
edits = []


def edit(path, old, new, count=1):
    edits.append((path, old, new, count))

ipc_header = 'rpcs3/Emu/IPC.h'
edit(ipc_header, '#include <unordered_map>\n', '#include <unordered_map>\n#include <mutex>\n')
edit(ipc_header, 'public:\n\t// Add new object if specified ipc_key is not used\n', '''public:
	// Observer-only borrowed traversal. Pin guest lifetimes/exclude writers first;
	// reject a still-held lock instead of waiting under the IDM read lock.
	template <class Visitor>
	bool emucap_observe(Visitor&& visitor) const
	{
		std::unique_lock<shared_mutex> lock(m_mutex, std::try_to_lock);
		if (!lock) return false;
		for (const auto& entry : m_map)
			if (!visitor(entry.first, entry.second.get())) return false;
		return true;
	}

	// Add new object if specified ipc_key is not used
''')

rsx_thread = 'rpcs3/Emu/RSX/RSXThread.cpp'
edit(rsx_thread, '#include "stdafx.h"\n', '#include "stdafx.h"\n' + HEADER)
edit(rsx_thread, '#include "Emu/emucap/native_scheduler.h"\n', '#include "Emu/emucap/native_scheduler.h"\n#include "native_vblank.h"\n')
# This entry is after the real creator/IDM locks, before ANY host clock read.
edit(rsx_thread, '\t\t\temucap_rpcs3::ThreadActor emucap_actor(emucap_rpcs3_pause_coordinator(), true);\n',
     '\t\t\tif (emucap_rpcs3::native_vblank::run_worker(this, [this](uint64_t time) { post_vblank_event(time); })) return;\n'
     '\t\t\temucap_rpcs3::ThreadActor emucap_actor(emucap_rpcs3_pause_coordinator(), true);\n')
edit(rsx_thread, '\t\tlast_guest_flip_timestamp = get_system_time() - 1000000;\n',
     '\t\tlast_guest_flip_timestamp = (emucap_rpcs3::native_scheduler::enabled() ? emucap_rpcs3::native_scheduler::guest_us() : get_system_time()) - 1000000;\n', count=2)
# Ready predates the renderer task loop. Service the independent observer hold
# here as well, without releasing Ready or executing any guest work. The host
# polling interval only rechecks lifecycle/hold conditions; it never drives time.
edit(rsx_thread, '\t\t\tEmu.WaitReady();\n',
     '\t\t\tif (emucap_rpcs3::native_scheduler::enabled())\n'
     '\t\t\t{\n'
     '\t\t\t\tif (external_interrupt_lock) wait_pause();\n'
     '\t\t\t\tthread_ctrl::wait_for(1000);\n'
     '\t\t\t}\n'
     '\t\t\telse Emu.WaitReady();\n')

bridge = 'rpcs3/Emu/emucap/emucap_rpcs3.cpp'
edit(bridge, '#include "stdafx.h"\n', '#include "stdafx.h"\n#include "native_timers.h"\n#include "emucap_rpcs3_audio.h"\n#include "emucap_rpcs3_rsxaudio.h"\n')
edit(bridge, '\t\tboot_ready_ = true;\n',
     '\t\tif (emucap_rpcs3::native_scheduler::enabled()) {\n'
     '\t\t\t// Actual worker entry/completion precedes the FIRST pause generation.\n'
     '\t\t\twait_until([] { return emucap_rpcs3::audio_device::worker_observed() && emucap_rpcs3::rsxaudio::no_audio_workers_finished() && emucap_rpcs3::native_timers::worker_finished(); });\n'
     '\t\t}\n'
     '\t\tboot_ready_ = true;\n')
edit(bridge, '#include "emucap_rpcs3.h"\n', '#include "emucap_rpcs3.h"\n' + HEADER + '#include "Emu/emucap/native_observe.h"\n#include "Emu/emucap/native_boundary.h"\n#include "Emu/emucap/native_replay.h"\n')
edit(bridge, 'EmucapRpcs3Boot g_boot;\n',
     'EmucapRpcs3Boot g_boot;\nstd::shared_ptr<emucap_rpcs3::observe::Partial> g_native_observation;\n')
edit(bridge, '\t\tauto write = [](uint64_t a, const uint8_t* in, size_t n) {\n',
     '\t\tauto write = [this](uint64_t a, const uint8_t* in, size_t n) {\n')
edit(bridge, '\t\t\tstd::memcpy(vm::g_base_addr + a, in, n);\n',
     '\t\t\tif (emucap_rpcs3::native_scheduler::enabled())\n'
     '\t\t\t{\n'
     '\t\t\t\tconst std::vector<uint8_t> payload(in, in + n);\n'
     '\t\t\t\tauto apply = [a, payload](emucap_rpcs3_replay::Position position, std::string& error) {\n'
     '\t\t\t\t\tif (!vm::check_addr((u32)a, vm::page_writable, (u32)payload.size())) { error = "RPC write mapping changed"; return false; }\n'
     '\t\t\t\t\temucap_rpcs3_replay::Event event; event.frame = g_flips.load(); event.kind = 1; event.region = 0; event.address = a; event.data = payload; event.position = position;\n'
     '\t\t\t\t\tif (!emucap_rpcs3::native_replay::record(std::move(event), error)) return false;\n'
     '\t\t\t\t\tstd::memcpy(vm::g_base_addr + a, payload.data(), payload.size());\n'
     '\t\t\t\t\tg_native_observation.reset(); return true;\n'
     '\t\t\t\t};\n'
     '\t\t\t\tstd::string error;\n'
     '\t\t\t\tif (Emu.IsRunning()) {\n'
     '\t\t\t\t\tauto ticket = emucap_rpcs3::native_boundary::enqueue([apply](const auto& boundary, std::string& failure) { return apply(boundary.position, failure); });\n'
     '\t\t\t\t\temucap_rpcs3_replay::Position position; return ticket->wait(position, error);\n'
     '\t\t\t\t}\n'
     '\t\t\t\tif (!pause_generation_ || !g_pause.is_quiescent(pause_generation_)) return false;\n'
     '\t\t\t\tconst auto p = emucap_rpcs3::native_scheduler::checkpoint();\n'
     '\t\t\t\treturn apply({p.tick, p.actor, p.sequence}, error);\n'
     '\t\t\t}\n'
     '\t\t\tstd::memcpy(vm::g_base_addr + a, in, n);\n')
edit(bridge, '\tvoid cancel_pending() override {\n',
     '\tvoid cancel_pending() override {\n\t\temucap_rpcs3::native_scheduler::cancel();\n\t\temucap_rpcs3::native_replay::cancel();\n\t\temucap_rpcs3::native_boundary::cancel();\n')
edit(bridge, '\t\t\tstd::memcpy(vm::g_base_addr + a, in, n);\n',
     '\t\t\tstd::memcpy(vm::g_base_addr + a, in, n);\n'
     '\t\t\tg_native_observation.reset();\n')
edit(bridge, '\t\tout.clear();\n',
     '\t\tout.clear();\n'
     '\t\tif (emucap_rpcs3::observe::enabled() && !g_native_observation && pause_generation_ && g_pause.is_quiescent(pause_generation_)) observe_boundary();\n')
edit(bridge, '\t\tout.push_back(std::move(s));\n',
     '\t\tif (emucap_rpcs3::native_scheduler::enabled())\n\t\t{\n'
     '\t\t\tconst auto position = emucap_rpcs3::native_scheduler::checkpoint();\n'
     '\t\t\ts.registers.emplace_back("scheduler.tick", position.tick);\n'
     '\t\t\ts.registers.emplace_back("scheduler.actor", position.actor);\n'
     '\t\t\ts.registers.emplace_back("scheduler.sequence", position.sequence);\n'
     '\t\t\tfor (const auto& word : emucap_rpcs3::native_scheduler::semantic_words()) if (word.first.rfind("vblank.", 0) == 0) s.registers.emplace_back("scheduler." + word.first, word.second);\n'
     '\t\t\ts.registers.emplace_back("journal.events", emucap_rpcs3::native_replay::events().size());\n'
     '\t\t\tif (!emucap_rpcs3::native_replay::events().empty()) {\n'
     '\t\t\t\tconst auto& last = emucap_rpcs3::native_replay::events().back();\n'
     '\t\t\t\ts.registers.emplace_back("journal.last.tick", last.position.tick);\n'
     '\t\t\t\ts.registers.emplace_back("journal.last.actor", last.position.actor);\n'
     '\t\t\t\ts.registers.emplace_back("journal.last.sequence", last.position.sequence);\n'
     '\t\t\t}\n'
     '\t\t}\n'
     '\t\tif (g_native_observation)\n\t\t{\n'
     '\t\t\ts.registers.emplace_back("observation.ram", *g_native_observation->ram);\n'
     '\t\t\ts.registers.emplace_back("observation.cpu", *g_native_observation->cpu);\n'
     '\t\t\ts.registers.emplace_back("observation.rsx_bank_subset", *g_native_observation->rsx_bank_subset);\n'
     '\t\t\tif (g_native_observation->rsx_device_subset) s.registers.emplace_back("observation.rsx_device_subset", *g_native_observation->rsx_device_subset);\n'
     '\t\t\tif (g_native_observation->audio_subset) s.registers.emplace_back("observation.audio_subset", *g_native_observation->audio_subset);\n'
     '\t\t\tif (g_native_observation->kernel_subset) s.registers.emplace_back("observation.kernel_subset", *g_native_observation->kernel_subset);\n'
     '\t\t\ts.registers.emplace_back("observation.shared_backing_bytes", g_native_observation->shared_backing_bytes);\n'
     '\t\t\ts.registers.emplace_back("observation.shared_backing_count", g_native_observation->shared_backing_count);\n'
     '\t\t\ts.registers.emplace_back("observation.container_count", g_native_observation->container_count);\n'
     '\t\t\ts.registers.emplace_back("observation.native_lv2_observed", g_native_observation->native_lv2_observed);\n'
     '\t\t\ts.registers.emplace_back("observation.ppu_control_count", g_native_observation->ppu_control_count);\n'
     '\t\t\ts.registers.emplace_back("observation.reservation_words_count", g_native_observation->reservation_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.prx_count", g_native_observation->prx_count);\n'
     '\t\t\ts.registers.emplace_back("observation.linkage_words_count", g_native_observation->linkage_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.ipc_words_count", g_native_observation->ipc_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.foreign_idm_words_count", g_native_observation->foreign_idm_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.dispatch_words_count", g_native_observation->dispatch_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.main_module_words_count", g_native_observation->main_module_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.timer_worker_words_count", g_native_observation->timer_worker_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.npdrm_words_count", g_native_observation->npdrm_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.pagefault_words_count", g_native_observation->pagefault_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.bgm_words_count", g_native_observation->bgm_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.spu_group_words_count", g_native_observation->spu_group_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.prx_names_words_count", g_native_observation->prx_names_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.vm_globals_words_count", g_native_observation->vm_globals_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.sysutil_words_count", g_native_observation->sysutil_words_count);\n'
     '\t\t\ts.registers.emplace_back("observation.foreign_idm_observed", g_native_observation->foreign_idm_observed);\n'
     '\t\t\ts.registers.emplace_back("observation.allocated_pages", g_native_observation->allocated_pages);\n'
     '\t\t\ts.registers.emplace_back("observation.cpu_count", g_native_observation->cpu_count);\n'
     '\t\t\ts.registers.emplace_back("observation.kernel_subset_count", g_native_observation->known_kernel_objects);\n'
     '\t\t\ts.registers.emplace_back("observation.unsupported_lv2_count", g_native_observation->unsupported_lv2_ids.size());\n'
     '\t\t}\n'
     '\t\tout.push_back(std::move(s));\n')
edit(bridge, '\t\tif (ready) return;\n', '\t\tif (ready && !emucap_rpcs3::observe::enabled() && !emucap_rpcs3::native_replay::active()) return;\n')
edit(bridge, '\t\t\t\tthrow std::runtime_error("RPCS3 stopped while halting");\n',
     '\t\t\t\tthrow std::runtime_error("RPCS3 stopped while halting");\n'
     '\t\t\tif (emucap_rpcs3::observe::enabled()) observe_boundary();\n')
edit(bridge, '\tvoid unhalt() override {\n', '\tvoid unhalt() override {\n\t\tg_native_observation.reset();\n')
edit(bridge, '\tbool boot_ready_ = false;\n',
     '\tvoid observe_boundary() {\n'
     '\t\tif (g_native_observation) return;\n'
     '\t\tauto result = std::make_shared<emucap_rpcs3::observe::Partial>();\n'
     '\t\tstd::string error;\n'
     '\t\tauto guard = [this] { return pause_generation_ && g_pause.is_quiescent(pause_generation_) && halted_rsx_ && !!halted_rsx_->external_interrupt_ack && !g_boot.cancelled(); };\n'
     '\t\tif (!emucap_rpcs3::observe::capture_ram_cpu_inventory(guard, pause_generation_, *result, error)) throw std::runtime_error(error);\n'
     '\t\tstd::fprintf(stderr, "[emucap-observe] RAM=%llx CPU=%llx pages=%llu cpus=%llu kernel_subset=%llu unsupported_lv2=%zu; kernel/devices domains remain unknown\\n",\n'
     '\t\t\tstatic_cast<unsigned long long>(*result->ram), static_cast<unsigned long long>(*result->cpu), static_cast<unsigned long long>(result->allocated_pages), static_cast<unsigned long long>(result->cpu_count), static_cast<unsigned long long>(result->known_kernel_objects), result->unsupported_lv2_ids.size());\n'
     '\t\tconst auto position = emucap_rpcs3::native_scheduler::checkpoint();\n'
     '\t\tstd::fprintf(stderr, "[emucap-observe-device] tick=%llu success=%u error=%s\\n", static_cast<unsigned long long>(position.tick), unsigned(bool(result->rsx_device_subset)), result->device_error.c_str());\n'
     '\t\tstd::fprintf(stderr, "[emucap-observe-resources] tick=%llu shared_backing_count=%llu bytes=%llu containers=%llu error=%s\\n", static_cast<unsigned long long>(position.tick), static_cast<unsigned long long>(result->shared_backing_count), static_cast<unsigned long long>(result->shared_backing_bytes), static_cast<unsigned long long>(result->container_count), result->coverage_error.c_str());\n'
     '\t\tstd::fprintf(stderr, "[emucap-observe-kernel-control] tick=%llu native_lv2=%u ppu_control=%llu reservation_words=%llu\\n", static_cast<unsigned long long>(position.tick), unsigned(result->native_lv2_observed), static_cast<unsigned long long>(result->ppu_control_count), static_cast<unsigned long long>(result->reservation_words_count));\n'
     '\t\tfor (const auto& object : result->lv2_types) std::fprintf(stderr, "[emucap-observe-lv2] tick=%llu actor=%llu sequence=%llu id=0x%08x type=0x%08x supported=%u\\n", static_cast<unsigned long long>(position.tick), static_cast<unsigned long long>(position.actor), static_cast<unsigned long long>(position.sequence), object.first, object.second, unsigned(std::find(result->unsupported_lv2_ids.begin(), result->unsupported_lv2_ids.end(), object.first) == result->unsupported_lv2_ids.end()));\n'
     '\t\tif (const char* directory = std::getenv("EMUCAP_RPCS3_NATIVE_WORDS_DIR"); directory && *directory) {\n'
     '\t\t\tstatic uint64_t trace_index = 0;\n'
     '\t\t\tconst auto path = std::string(directory) + "/" + std::to_string(++trace_index) + ".json";\n'
     '\t\t\tif (!emucap_rpcs3::observe::write_trace(*result, position.tick, position.actor, position.sequence, path, error)) throw std::runtime_error(error);\n'
     '\t\t}\n'
     '\t\tg_native_observation = std::move(result);\n'
     '\t}\n'
     '\tbool boot_ready_ = false;\n')

# The common Producer remains parent-owned. Compile its verified source as an
# isolated override; the bridge uses its explicit restore validation marker.
edit(bridge, 'std::unique_ptr<emucap_producer::Producer> g_producer;\n', '')
edit(bridge, 'class Rpcs3Backend : public emucap_producer::Backend {\n',
     'std::unique_ptr<emucap_producer::Producer> g_producer;\n'
     'bool observe_replay_witness(const emucap_rpcs3::native_boundary::Frozen& boundary, emucap_rpcs3_replay::ObservedWitness& witness, std::string& error) {\n'
     '\temucap_rpcs3::observe::Partial partial;\n'
     '\tif (!emucap_rpcs3::observe::capture_ram_cpu_inventory([&] { return boundary.valid(); }, boundary.generation, partial, error)) return false;\n'
     '\twitness.domains[0] = partial.ram; witness.domains[1] = partial.cpu;\n'
     '\t// Kernel/other devices remain absent until their complete native inventories are proven.\n'
     '\treturn true;\n}\n'
     'class Rpcs3Backend : public emucap_producer::Backend {\n')
edit(bridge, '\tvoid set_buttons(uint64_t mask) override {\n',
     '\tvoid set_buttons(uint64_t mask) override {\n'
     '\t\tif (!emucap_rpcs3::native_scheduler::enabled()) { apply_input_raw(mask); return; }\n'
     '\t\tauto apply = [this, mask](emucap_rpcs3_replay::Position position, std::string& error) {\n'
     '\t\t\temucap_rpcs3_replay::Event event; event.frame = g_flips.load(); event.position = position; event.address = mask;\n'
     '\t\t\tif (!emucap_rpcs3::native_replay::record(std::move(event), error)) return false;\n'
     '\t\t\tapply_input_raw(mask); return true;\n'
     '\t\t};\n'
     '\t\tstd::string error;\n'
     '\t\tif (Emu.IsRunning()) {\n'
     '\t\t\tauto ticket = emucap_rpcs3::native_boundary::enqueue([apply](auto& boundary, std::string& e) { return apply(boundary.position, e); });\n'
     '\t\t\temucap_rpcs3_replay::Position p; if (!ticket->wait(p, error)) throw std::runtime_error(error);\n'
     '\t\t} else {\n'
     '\t\t\tif (!pause_generation_ || !g_pause.is_quiescent(pause_generation_)) throw std::runtime_error("RPC input requires an acknowledged boundary");\n'
     '\t\t\tconst auto p = emucap_rpcs3::native_scheduler::checkpoint();\n'
     '\t\t\tif (!apply({p.tick, p.actor, p.sequence}, error)) throw std::runtime_error(error);\n'
     '\t\t}\n'
     '\t}\n'
     '\tvoid apply_input_raw(uint64_t mask) {\n')
edit(bridge, '\t\tboot_ready_ = true;\n\t\treturn true;\n',
     '\t\tboot_ready_ = true;\n'
     '\t\tconst char* replay_path = std::getenv("EMUCAP_RPCS3_REPLAY");\n'
     '\t\tif (replay_path && *replay_path) {\n'
     '\t\t\tstd::vector<uint8_t> bytes;\n'
     '\t\t\tif (!emucap_rpcs3::native_scheduler::enabled() || !g_producer || !g_producer->handoff_pending()) { error = "RPC replay requires its development scheduler and inherited handoff"; return false; }\n'
     '\t\t\tif (!emucap_producer::read_file(replay_path, bytes, error) || !emucap_rpcs3::native_replay::begin(bytes, g_producer->handoff_frame(), error)) return false;\n'
     '\t\t\tunsetenv("EMUCAP_RPCS3_REPLAY");\n'
     '\t\t\thalt();\n'
     '\t\t\tconst auto p = emucap_rpcs3::native_scheduler::checkpoint();\n'
     '\t\t\temucap_rpcs3::native_boundary::Frozen initial{{p.tick, p.actor, p.sequence}, pause_generation_, halted_rsx_};\n'
     '\t\t\tif (!emucap_rpcs3::native_replay::initial_checkpoint(initial, error)) return false;\n'
     '\t\t\tif (emucap_rpcs3::native_replay::active()) unhalt();\n'
     '\t\t\tif (!emucap_rpcs3::native_replay::wait_until_target(error)) return false;\n'
     '\t\t}\n'
     '\t\treturn true;\n')
edit(bridge, '\t\tconst bool ready = Emu.IsReady();\n',
     '\t\tif (emucap_rpcs3::native_scheduler::enabled() && Emu.IsRunning() && !emucap_rpcs3::native_boundary::retained()) {\n'
     '\t\t\tauto ticket = emucap_rpcs3::native_boundary::enqueue([](auto& boundary, std::string&) { emucap_rpcs3::native_boundary::retain(boundary); return true; });\n'
     '\t\t\temucap_rpcs3_replay::Position p; std::string failure;\n'
     '\t\t\tif (!ticket->wait(p, failure)) throw std::runtime_error(failure);\n'
     '\t\t}\n'
     '\t\tconst bool ready = Emu.IsReady();\n')
edit(bridge, '\tbool save_state(std::vector<uint8_t>&, std::string& error) override { error = "RPCS3 savestates are not wired to emucap"; return false; }\n',
     '\tbool save_state(std::vector<uint8_t>& bytes, std::string& error) override {\n'
     '\t\tconst auto p = emucap_rpcs3::native_scheduler::checkpoint();\n'
     '\t\temucap_rpcs3::native_boundary::Frozen boundary{{p.tick, p.actor, p.sequence}, pause_generation_, halted_rsx_};\n'
     '\t\temucap_rpcs3_replay::ObservedWitness witness;\n'
     '\t\tif (!observe_replay_witness(boundary, witness, error)) return false;\n'
     '\t\treturn emucap_rpcs3::native_replay::save(g_flips.load(), boundary.position, witness, bytes, error);\n'
     '\t}\n'
     '\tbool restarts_to_load() const override { return supports_state(); }\n'
     '\tbool restart_for_load(const std::vector<uint8_t>& bytes, uint64_t frame, std::string& error) override { return emucap_rpcs3::native_replay::restart(bytes, frame, content_, error); }\n')
edit(bridge, '\tif (!g_producer->start()) {\n',
     '\temucap_rpcs3::native_replay::configure([] { return g_flips.load(); }, observe_replay_witness,\n'
     '\t\t[](uint64_t mask) { g_backend->apply_input_raw(mask); },\n'
     '\t\t[](uint64_t mask) { if (!g_producer) return false; g_producer->restore_input_override(mask); return g_producer->notify_restore_validated(); });\n'
     '\tif (!g_producer->start()) {\n')


ppu = 'rpcs3/Emu/Cell/PPUThread.cpp'
edit(ppu, '#include "PPUThread.h"\n', '#include "PPUThread.h"\n' + HEADER)
# Native LARX's short TSC cache window is a host-time optimization. Always take
# the canonical reservation acquisition path in the controlled static profile.
edit(ppu,
     '\tif ((addr & addr_mask) == (ppu.last_faddr & addr_mask) && (perf0.get() - ppu.last_ftsc) < 600 && (vm::reservation_acquire(addr) & -128) == ppu.last_ftime)\n',
     '\tif (!emucap_rpcs3::native_scheduler::enabled() && (addr & addr_mask) == (ppu.last_faddr & addr_mask) && (perf0.get() - ppu.last_ftsc) < 600 && (vm::reservation_acquire(addr) & -128) == ppu.last_ftime)\n')
edit(ppu, '\tprio.raw().prio = _prio;\n',
     '\tprio.raw().prio = _prio;\n'
     '\tensure(emucap_rpcs3::native_scheduler::reserve(id, _prio));\n')
modules = 'rpcs3/Emu/Cell/PPUModule.cpp'
edit(modules, '#include "Emu/Cell/PPUModule.h"\n',
     '#include "Emu/Cell/PPUModule.h"\n#include "Emu/emucap/native_prx.h"\n' + HEADER)
edit(modules, '// Initialize static modules.\n', r'''namespace emucap_rpcs3::native_prx {
bool capture_linkage(prx::References& imports, linkage::State& output, std::string& error)
{
	if (!g_fxo->is_init<ppu_linkage_info>()) {
		output.words = {{"linkage.present", 0}}; error.clear(); return true;
	}
	auto& native = g_fxo->get<ppu_linkage_info>();
	// lib_lock has atomic writers under READER locks upstream: acquire exclusive
	// guards here after all guest actors acknowledged, and reject a live holder.
	std::unique_lock<shared_mutex> root(native.mutex, std::try_to_lock);
	std::unique_lock<shared_mutex> library(native.lib_lock_mutex, std::try_to_lock);
	if (!root || !library) { error = "linkage writer is not excluded at frozen generation"; return false; }
	linkage::References known;
	if (!native.modules.empty() && !catalog(known, error)) return false;
	linkage::State state;
	if (!linkage::capture(native, known, state, imports, error)) return false;
	state.words.insert(state.words.begin(), {"linkage.present", 1});
	output = std::move(state); return true;
}
}

// Initialize static modules.
''')
edit(modules, '\tppu_module_manager::initialize_modules();\n', r'''	ppu_module_manager::initialize_modules();
	if (emucap_rpcs3::native_scheduler::enabled()) {
		emucap_rpcs3::linkage::References known;
		std::string error;
		bool valid = true;
		// Snapshot the compiled registry at trusted native initialization, before
		// guest HLE code can change linkage/descriptor pointer associations.
		for (const auto& module : ppu_module_manager::get()) {
			if (!module.second) { valid = false; error = "null compiled PPU catalog module"; break; }
			for (const auto& function : module.second->functions)
				valid &= known.add_function({module.first, function.first, emucap_rpcs3::prx::ImportKind::function}, function.second, error);
			for (const auto& variable : module.second->variables) {
				const emucap_rpcs3::prx::ImportIdentity identity{module.first, variable.first, emucap_rpcs3::prx::ImportKind::variable};
				valid &= known.add_variable(identity, variable.second, error);
				if (variable.second.var) valid &= known.add_storage(identity, *variable.second.var, error);
				if (variable.second.init) valid &= known.add_initializer(identity, variable.second.init, error);
			}
		}
		if (!valid && error.empty()) error = "invalid compiled PPU catalog associations";
		emucap_rpcs3::native_prx::remember_catalog(std::move(known), std::move(error));
	}
''')
edit(ppu, '\tcmd_queue[pos] = cmd;\n',
     '\tcmd_queue[pos] = cmd;\n\temucap_rpcs3::native_scheduler::command_ready(id);\n')
edit(ppu, '\tcmd_queue[pos] = *list.begin();\n',
     '\tcmd_queue[pos] = *list.begin();\n\temucap_rpcs3::native_scheduler::command_ready(id);\n')
edit(ppu, 'cmd64 ppu_thread::cmd_wait()\n{\n\twhile (true)\n\t{\n',
     'cmd64 ppu_thread::cmd_wait()\n{\n\twhile (true)\n\t{\n'
     '\t\tif (!emucap_rpcs3::native_scheduler::admit(*this)) return {};\n')
# Force an interpreter return after each instruction only in development mode;
# a native decoder chain must not run through another actor's quantum.
edit(ppu, '\t\tfn->fn(*this, {*op}, op, state ? &ppu_ret : fn + 1);\n',
     '\t\tfn->fn(*this, {*op}, op, (state || emucap_rpcs3::native_scheduler::enabled()) ? &ppu_ret : fn + 1);\n'
     '\t\tif (!emucap_rpcs3::native_scheduler::instruction(*this)) return;\n')
lv2 = 'rpcs3/Emu/Cell/lv2/lv2.cpp'
edit(lv2, '#include "stdafx.h"\n', '#include "stdafx.h"\n' + HEADER)
edit(lv2, '#include "stdafx.h"\n', '#include "stdafx.h"\n#include "Emu/emucap/native_lv2.h"\n')
# The lambdas are lexically inside the existing public member, so they can read
# its private native queues without header/layout/vtable changes. Registration
# only publishes adapter callback pointers; capture itself remains const.
edit(lv2, 'ppu_thread* lv2_obj::get_running_ppu(u32 index)\n{\n', r'''ppu_thread* lv2_obj::get_running_ppu(u32 index)
{
	emucap_rpcs3::native_lv2::install(
		+[](const emucap_rpcs3::native_lv2::References& refs, emucap_rpcs3::native_lv2::Words& output, std::string& error) -> bool {
			std::lock_guard lock(lv2_obj::g_mutex);
			emucap_rpcs3::native_lv2::Words words;
			auto put = [&](std::string key, u64 value) { words.emplace_back(std::move(key), value); };
			put("native_lv2.schema", 1); put("native_lv2.pending", g_pending);
			put("native_lv2.ready", g_scheduler_ready.load());
			put("native_lv2.priority_order_tag", g_priority_order_tag.load());
			put("native_lv2.ppu_slots", g_cfg.core.ppu_threads.get());
			std::vector<u32> visited;
			for (auto* ppu = +g_ppu; ppu; ppu = +ppu->next_ppu) {
				u32 id = 0;
				if (!refs.cpu(ppu, id, true, error)) return false;
				if (!id || std::find(visited.begin(), visited.end(), id) != visited.end()) { error = "invalid native LV2 runnable queue cycle"; return false; }
				put("native_lv2.run_queue." + std::to_string(visited.size()), id);
				visited.push_back(id);
			}
			put("native_lv2.run_queue.count", visited.size());
			put("native_lv2.timeouts.count", g_waiting.size());
			for (size_t i = 0; i < g_waiting.size(); ++i) {
				u32 id = 0;
				if (!g_waiting[i].second || !refs.cpu(g_waiting[i].second, id, false, error)) return false;
				const auto prefix = "native_lv2.timeout." + std::to_string(i);
				put(prefix + ".deadline_us", g_waiting[i].first); put(prefix + ".actor", id);
			}
			put("native_lv2.to_sleep.count", g_to_sleep.size());
			for (size_t i = 0; i < g_to_sleep.size(); ++i) {
				u32 id = 0;
				if (!g_to_sleep[i] || !refs.cpu(g_to_sleep[i], id, false, error)) return false;
				put("native_lv2.to_sleep." + std::to_string(i), id);
			}
			output = std::move(words); error.clear(); return true;
		},
		+[](const emucap_rpcs3::native_lv2::References& refs, emucap_rpcs3::native_lv2::Words& output, std::string& error) -> bool {
			emucap_rpcs3::native_lv2::Words words;
			auto put = [&](std::string key, u64 value) { words.emplace_back(std::move(key), value); };
			put("to_awake.count", g_to_awake.size());
			for (size_t i = 0; i < g_to_awake.size(); ++i) {
				u32 id = 0;
				if (!g_to_awake[i] || !refs.cpu(g_to_awake[i], id, false, error)) return false;
				put("to_awake." + std::to_string(i), id);
			}
			size_t count = 0;
			for (const void* notification : g_to_notify) {
				if (!notification) break;
				u32 kind = 3, id = 0;
				if (notification != &g_to_notify && !refs.notification(notification, kind, id, error)) return false;
				const auto prefix = "to_notify." + std::to_string(count++);
				put(prefix + ".kind", kind); put(prefix + ".target", id);
			}
			put("to_notify.count", count); put("postpone_notify_barrier", g_postpone_notify_barrier);
			output = std::move(words); error.clear(); return true;
		});
''')
edit(lv2, '\t\tppu_log.trace("awake(): %s", cpu->id);\n',
     '\t\tensure(emucap_rpcs3::native_scheduler::command_ready(cpu->id));\n'
     '\t\tppu_log.trace("awake(): %s", cpu->id);\n')
edit(lv2, 'bool lv2_obj::wait_timeout(u64 usec, ppu_thread* cpu, bool scale, bool is_usleep)\n{\n',
     'bool lv2_obj::wait_timeout(u64 usec, ppu_thread* cpu, bool scale, bool is_usleep)\n{\n'
     '\tif (cpu && emucap_rpcs3::native_scheduler::enabled() && emucap_rpcs3::LogicalWait::active())\n'
     '\t\treturn emucap_rpcs3::native_scheduler::wait_timeout(*cpu, usec);\n')
edit(lv2, '\tif (const u64 freq = s_yield_frequency)\n',
     '\tif (emucap_rpcs3::native_scheduler::enabled())\n\t{\n'
     '\t\tstd::vector<uint32_t> window;\n'
     '\t\tfor (auto ppu = +g_ppu; ppu; ppu = +ppu->next_ppu) window.push_back(ppu->id);\n'
     '\t\tensure(emucap_rpcs3::native_scheduler::publish_run_queue(window));\n'
     '\t}\n'
     '\telse if (const u64 freq = s_yield_frequency)\n')
cpu = 'rpcs3/Emu/CPU/CPUThread.cpp'
edit(cpu, '#include "CPUThread.h"\n', '#include "CPUThread.h"\n' + HEADER)
edit(cpu, '\tcleanup.cleanup();\n',
     '\tcleanup.cleanup();\n'
     '\tif (get_class() == thread_class::ppu) emucap_rpcs3::native_scheduler::retire(id);\n')
system = 'rpcs3/Emu/System.cpp'
edit(system, '#include "stdafx.h"\n', '#include "stdafx.h"\n' + HEADER)
edit(system, 'void Emulator::RunPPU()\n{\n',
     'void Emulator::RunPPU()\n{\n'
     '\tensure(emucap_rpcs3::native_scheduler::start());\n')
edit(system, '\temucap_rpcs3_stop();\n',
     '\temucap_rpcs3::native_scheduler::cancel();\n\temucap_rpcs3_stop();\n')
timer_tu = 'rpcs3/Emu/Cell/lv2/sys_timer.cpp'
edit(timer_tu, '#include "stdafx.h"\n', '#include "stdafx.h"\n#include "native_timers.h"\n' + HEADER)
edit(timer_tu, 'void lv2_timer_thread::operator()()\n{\n',
     'void lv2_timer_thread::operator()()\n{\n\tif (emucap_rpcs3::native_timers::run_worker()) return;\n')
edit(timer_tu, '\tg_fxo->get<named_thread<lv2_timer_thread>>()([]{});\n',
     '\tif (!emucap_rpcs3::native_scheduler::enabled()) g_fxo->get<named_thread<lv2_timer_thread>>()([]{});\n')

clock = 'rpcs3/Emu/Cell/lv2/sys_time.cpp'
edit(clock, '#include "stdafx.h"\n', '#include "stdafx.h"\n' + HEADER)
edit(clock, 'u64 get_timebased_time()\n{\n',
     'u64 get_timebased_time()\n{\n'
     '\tif (emucap_rpcs3::native_scheduler::enabled()) return emucap_rpcs3::native_scheduler::timebase();\n')
edit(clock, 'u64 get_guest_system_time(u64 time)\n{\n',
     'u64 get_guest_system_time(u64 time)\n{\n'
     '\tif (emucap_rpcs3::native_scheduler::enabled()) return emucap_rpcs3::native_scheduler::guest_us();\n')
edit(clock, '\tsys_time.trace("sys_time_get_current_time(sec=*0x%x, nsec=*0x%x)", sec, nsec);\n',
     '\tsys_time.trace("sys_time_get_current_time(sec=*0x%x, nsec=*0x%x)", sec, nsec);\n'
     '\tif (emucap_rpcs3::native_scheduler::enabled())\n\t{\n'
     '\t\tif (!sec) return CELL_EFAULT;\n'
     '\t\tconst auto now = emucap_rpcs3::native_scheduler::guest_us();\n'
     '\t\t*sec = 1704067200ll + now / 1000000;\n'
     '\t\tif (!nsec) return CELL_EFAULT;\n'
     '\t\t*nsec = (now % 1000000) * 1000;\n'
     '\t\treturn CELL_OK;\n\t}\n')
event = 'rpcs3/Emu/Cell/lv2/sys_event.cpp'
edit(event, '#include "sys_event.h"\n', '#include "sys_event.h"\n' + HEADER + '#include "native_vblank.h"\n')
edit(event,
     '\tstd::lock_guard lock(mutex);\n\n\tif (!exists)\n',
     '\tstd::unique_lock lock(mutex, std::defer_lock);\n'
     '\tif (!emucap_rpcs3::native_vblank::borrow_queue_mutex(this)) lock.lock();\n'
     '\n\tif (!exists)\n')
edit(event, 'error_code sys_event_port_send(u32 eport_id, u64 data1, u64 data2, u64 data3)\n{\n',
     'error_code sys_event_port_send(u32 eport_id, u64 data1, u64 data2, u64 data3)\n{\n'
     '\tu32 emucap_result = 0;\n'
     '\tif (emucap_rpcs3::native_vblank::send_on_locked_port(eport_id, data1, data2, data3, emucap_result)) return emucap_result;\n')
edit(event,
     '\t\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\t\tif (!emucap_wait) return {};\n'
     '\t\t\tppu.state.wait(state);\n'
     '\t\t\tif (!emucap_wait.finish()) return {};\n',
     '\t\t\tif (!emucap_rpcs3::native_scheduler::begin_event_wait(ppu)) return {};\n'
     '\t\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\t\tif (!emucap_wait) return {};\n'
     '\t\t\tppu.state.wait(state);\n'
     '\t\t\tif (!emucap_rpcs3::native_scheduler::await_native_wait(ppu.id)) return {};\n'
     '\t\t\tif (!emucap_wait.finish()) return {};\n')
threads = 'rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp'
edit(threads, '#include "sys_ppu_thread.h"\n', '#include "sys_ppu_thread.h"\n' + HEADER)
edit(threads, '\t\tthread->joiner.notify_one();\n',
     '\t\tthread->joiner.notify_one();\n'
     '\t\tensure(emucap_rpcs3::native_scheduler::command_ready(thread->id));\n')
edit(threads,
     '\t{\n\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return {};\n'
     '\t\t(*thread.ptr)();\n'
     '\t\tif (!emucap_wait.finish()) return {};\n\t}\n',
     '\t{\n'
     '\t\tif (!emucap_rpcs3::native_scheduler::begin_join_wait(ppu, thread->id)) return {};\n'
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return {};\n'
     '\t\t(*thread.ptr)();\n'
     '\t\tif (!emucap_rpcs3::native_scheduler::await_native_wait(ppu.id)) return {};\n'
     '\t\tif (!emucap_wait.finish()) return {};\n\t}\n')
# Requires Galileo's separately reviewed zombie pause patch; never rewrite it.
edit(threads,
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return;\n'
     '\t\tthread_ctrl::wait_on(ppu.joiner, ppu_join_status::zombie);\n'
     '\t\tif (!emucap_wait.finish()) return;\n',
     '\t\tif (!emucap_rpcs3::native_scheduler::begin_zombie_wait(ppu)) return;\n'
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return;\n'
     '\t\tthread_ctrl::wait_on(ppu.joiner, ppu_join_status::zombie);\n'
     '\t\tif (!emucap_rpcs3::native_scheduler::await_native_wait(ppu.id)) return;\n'
     '\t\tif (!emucap_wait.finish()) return;\n')


def _mcp_bridge(text):
    """Compose only the exclusive MCP delta AFTER the pinned original overlay."""
    def one(old,new):
        nonlocal text
        if text.count(old)!=1:raise ValueError('MCP bridge seam changed: '+old[:90])
        text=text.replace(old,new,1)
    def method(signature,replacement):
        nonlocal text
        if text.count(signature)!=1:raise ValueError('MCP method seam changed: '+signature)
        start=text.index(signature);opening=text.index('{',start)
        depth=0;quote=None;line=False;block=False;escape=False;i=opening
        while i<len(text):
            ch=text[i];pair=text[i:i+2]
            if line:
                if ch=='\n':line=False
            elif block:
                if pair=='*/':block=False;i+=1
            elif quote:
                if escape:escape=False
                elif ch=='\\':escape=True
                elif ch==quote:quote=None
            elif pair=='//':line=True;i+=1
            elif pair=='/*':block=True;i+=1
            elif ch in ('"',"'"):quote=ch
            elif ch=='{':depth+=1
            elif ch=='}':
                depth-=1
                if not depth:
                    text=text[:start]+replacement+text[i+1:];return
            i+=1
        raise ValueError('unclosed MCP method '+signature)
    one('#include "Emu/emucap/native_boundary.h"\n',
        '#include "Emu/emucap/native_boundary.h"\n#include "Emu/emucap/native_mcp_input.h"\n')
    method('EmucapRpcs3InputTuple emucap_rpcs3_read_input_tuple() {',r'''EmucapRpcs3InputTuple emucap_rpcs3_read_input_tuple() {
    if(emucap_rpcs3::native_mcp_input::requested()) {
        emucap_rpcs3::mcp::Tuple tuple;std::string error;
        if(!emucap_rpcs3::native_mcp_input::read_tuple(tuple,error)) {
            std::fprintf(stderr,"[emucap-mcp] unsupported input read: %s\n",error.c_str());
            // Never unwind through a Native -fno-exceptions cellPad caller
            // holding g_pad_mutex, or return a fabricated Guest pad result.
            emucap_rpcs3::native_input_profile::reject_external_v1("MCP tuple read has no current lease");
            std::abort();
        }
        return {tuple.active,tuple.d1,tuple.d2};
    }
    return {g_emucap_pad_active.load(),g_emucap_pad_digital1.load(),g_emucap_pad_digital2.load()};
}''')
    one('\t\tauto write = [this](uint64_t a, const uint8_t* in, size_t n) {\n',
        '\t\tauto write = [this](uint64_t a, const uint8_t* in, size_t n) {\n'
        '\t\t\tif(emucap_rpcs3::native_mcp_input::requested())return false; // BEFORE mapping/journal/stores.\n')
    one('\tvoid set_buttons(uint64_t mask) override {\n',
        '\tvoid set_buttons(uint64_t mask) override {\n'
        '\t\tif(emucap_rpcs3::native_mcp_input::requested())throw std::runtime_error("MCP input requires its retained Common context");\n')
    one('\tvoid apply_input_raw(uint64_t mask) {\n',
        '\tvoid apply_input_raw(uint64_t mask) {\n'
        '\t\tif(emucap_rpcs3::native_mcp_input::requested())throw std::runtime_error("MCP raw input requires an explicit owner write borrow");\n')
    one('\tbool controlled_start() const override { return true; }\n',r'''
    bool input_transaction(const emucap_producer::InputRequest& request,emucap_producer::InputCommit context,
                           emucap_producer::InputReceipt& receipt,std::string& error) override {
        if(!emucap_rpcs3::native_mcp_input::requested())
            return Backend::input_transaction(request,std::move(context),receipt,error);
        receipt={};
        if(request.pointer.present||(request.mask&~uint64_t{0xffff})||context.target().backend!=this) {
            error="MCP unsupported/foreign input request before effects";return false;
        }
        auto result=std::make_shared<emucap_producer::InputReceipt>();
        auto apply=[request,context,result](emucap_rpcs3::native_boundary::Frozen& boundary,std::string& why) {
            auto publication=emucap_rpcs3::native_mcp_input::live(boundary,request,context,g_flips.load(),why);
            if(!publication)return emucap_rpcs3::BoundaryQueue::Outcome(false);
            *result=publication->receipt;
            g_native_observation.reset();
            return emucap_rpcs3::BoundaryQueue::Outcome::committed(*result,std::move(publication));
        };
        if(Emu.IsRunning()) {
            auto ticket=emucap_rpcs3::native_boundary::enqueue_transaction(std::move(apply));
            emucap_rpcs3_replay::Position position;
            // NO MCP/IDM/Pad/publication/controller lock while waiting.
            if(!ticket->wait(position,error))return false;
        } else {
            auto held=pin_controller_hold();
            emucap_rpcs3::native_boundary::Frozen boundary(held,context.target());
            if(!boundary.check(error))return false;
            auto completion=apply(boundary,error);
            if(!completion.ok())return false;
            receipt=*result;return receipt.status==emucap_producer::InputStatus::committed;
        }
        receipt=*result;return receipt.status==emucap_producer::InputStatus::committed;
    }
    bool legacy_restore_input(const emucap_producer::InputRequest& request,emucap_producer::InputCommit context,
                              emucap_producer::InputReceipt& receipt,std::string& error) override {
        if(!emucap_rpcs3::native_mcp_input::requested())
            return Backend::legacy_restore_input(request,std::move(context),receipt,error);
        receipt={};error="MCP restore requires actual selected restore context and boundary borrow";return false;
    }
    bool controlled_start() const override { return true; }
''')
    one('\tbool wait_until_ready(std::string& error) override {\n',r'''    bool wait_until_ready(std::string& error) override {
        // Actual Common service entry (prepare_self_paced), before startup
        // waits/callbacks. TLS exit drains before cancel returns to Common join.
        if(emucap_rpcs3::native_scheduler::enabled()&&
           (!controller_slot_.service_enter(error)||!g_producer||
            !controller_slot_.claimTarget(g_producer->input_target(),error)))return false;
''')
    method('\tvoid cancel_pending() override {',r'''    void cancel_pending() override {
        // Common already revoked InputCommit BEFORE reaching this ingress.
        // No MCP/Native/slot lock spans a wakeup, drain wait or service join.
        std::string error;
        if(!emucap_rpcs3::native_mcp_input::close(error))throw std::runtime_error(error);
        native_cancelled_.store(true,std::memory_order_release);
        g_boot.cancel();g_pause.cancel(); // actual guards revoked before metadata detach
        controller_slot_.revoke(); // metadata only: NEVER foreign native dtor
        emucap_rpcs3::native_boundary::cancel(); // wake parked/cold ACK before other drains
        emucap_rpcs3::native_scheduler::cancel();
        emucap_rpcs3::native_replay::cancel();
        if(!controller_slot_.await_drained(error))throw std::runtime_error(error);
    }''')
    one('\tvoid release_rsx() {\n','\tvoid release_rsx() {\n'
        '\t\tif(emucap_rpcs3::native_scheduler::enabled()){std::string error;if(!controller_slot_.release(error))throw std::runtime_error(error);halted_rsx_=nullptr;return;}\n')
    one('\tvoid halt() override {\n','\tvoid halt() override {\n'
        '\t\tif(emucap_rpcs3::native_mcp_input::requested()&&!emucap_rpcs3::native_scheduler::enabled())throw std::runtime_error("MCP requires the actual Native scheduler before access");\n'
        '\t\tif(emucap_rpcs3::native_scheduler::enabled()){halt_native();return;}\n')
    one('\tvoid cpu_state(std::vector<CpuState>& out) override {\n',r'''    void cpu_state(std::vector<CpuState>& out) override {
        auto native_pin=pin_controller_hold();
        if(emucap_rpcs3::native_mcp_input::requested()&&(!native_pin||!native_pin->valid()))
            throw std::runtime_error("Native CPU observation requires its retained controller storage");
        if(emucap_rpcs3::native_mcp_input::requested()&&!emucap_rpcs3::native_scheduler::enabled())
            throw std::runtime_error("MCP CPU observation has no Native scheduler");
''')
    method('\tbool advance(uint64_t frames, int64_t /*deadline_ms*/, uint64_t& completed, std::string& error) override {',r'''    bool advance(uint64_t frames,int64_t,uint64_t& completed,std::string& error) override {
        completed=0;halt();const uint64_t before=g_flips.load();
        if(emucap_rpcs3::native_scheduler::enabled()) {
            // Local pin precedes EVERY renderer access; scope ends BEFORE
            // unhalt/CPU progress and the following frame wait.
            auto held=pin_controller_hold();
            emucap_rpcs3::native_boundary::Frozen boundary(held,g_producer->input_target());
            if(!boundary.check(error))return false;
            auto* renderer=held->renderer();
            if(!renderer){error="Native frame advance renderer revoked";return false;}
            renderer->emucap_pause_after_flips(static_cast<u32>(frames));
        } else {
            auto* renderer=::rsx::get_current_renderer();
            if(!renderer){error="RPCS3 renderer is unavailable";return false;}
            renderer->emucap_pause_after_flips(static_cast<u32>(frames));
        }
        unhalt();wait_until([]{return Emu.IsPaused()||Emu.IsStopped();});
        if(Emu.IsStopped()){completed=g_flips.load()-before;error="guest_stopped";return false;}
        halt();completed=g_flips.load()-before;return true;
    }''')
    one('\tbool boot_ready_ = false;\n',r'''
    emucap_rpcs3::native_boundary::RuntimeRead pin_controller_hold() {
        return controller_slot_.runtimeRead(g_producer?g_producer->input_target():emucap_producer::InputTarget{});
    }
    void halt_native() {
        std::string error;if(!wait_until_ready(error))throw std::runtime_error(error);
        const auto target=g_producer?g_producer->input_target():emucap_producer::InputTarget{};
        std::fprintf(stderr,"[emucap-mcp-halt] ready=%d running=%d paused=%d retained=%d\n",
            Emu.IsReady(),Emu.IsRunning(),Emu.IsPaused(),emucap_rpcs3::native_boundary::retained());
        if(Emu.IsRunning()) {
            emucap_rpcs3_replay::Position p;
            if(!emucap_rpcs3::native_boundary::retain_for_controller(target,p,error))throw std::runtime_error(error);
        }
        if(!Emu.IsReady()) {
            wait_until([]{return Emu.IsRunning()||Emu.IsPaused();});
            on_main_thread([]{if(Emu.IsRunning())Emu.Pause(false,false);
                if(!Emu.IsPaused())throw std::runtime_error("MCP controller cannot pause Native");});
        }
        pause_generation_=g_pause.request_pause();
        if(!emucap_rpcs3::native_boundary::notify_cpus(error)||!g_pause.wait_until_quiescent(pause_generation_))
            throw std::runtime_error(error.empty()?"MCP CPU pause cancelled":error);
        auto held=pin_controller_hold();
        if(!held) {
            const auto p=emucap_rpcs3::native_scheduler::checkpoint();
            auto created=emucap_rpcs3::native_boundary::ControllerHold::acquire({p.tick,p.actor,p.sequence},
                pause_generation_,target,[]{return g_boot.cancelled();},error);
            if(!created||!controller_slot_.install(std::move(created),error))throw std::runtime_error(error.empty()?"MCP controller cancelled before install":error);
            held=pin_controller_hold();
        }
        if(!held||!held->valid())throw std::runtime_error("actual MCP controller hold revoked");
        if(!held->acknowledge_retained(error))throw std::runtime_error(error);
        halted_rsx_=held->renderer();
        if(emucap_rpcs3::native_mcp_input::requested()) {
            emucap_rpcs3::native_boundary::Frozen boundary(held,target);
            if(!emucap_rpcs3::native_mcp_input::activate(boundary,target,error))throw std::runtime_error(error);
        }
        if(emucap_rpcs3::observe::enabled())observe_boundary();
    }
    emucap_rpcs3::native_boundary::ControllerSlot controller_slot_;
    std::atomic<bool> native_cancelled_{false};
    bool boot_ready_ = false;
''')
    one('\t\tauto guard = [this] { return pause_generation_ && g_pause.is_quiescent(pause_generation_) && halted_rsx_ && !!halted_rsx_->external_interrupt_ack && !g_boot.cancelled(); };\n',
        '\t\tauto controller_pin=pin_controller_hold();\n'
        '\t\temucap_rpcs3::native_boundary::Frozen controller_frame(controller_pin,g_producer->input_target());\n'
        '\t\tauto guard = [&] { return controller_frame.check(error); };\n')
    one('\tg_pause.cancel();\n\tg_producer->stop();\n','\tg_producer->stop();\n')
    one('\tif (!g_producer->start()) {\n',r'''
    g_managed.store(true,std::memory_order_release);
    std::string mcp_error;
    if(!emucap_rpcs3::native_mcp_input::starting(g_producer->input_target(),mcp_error)) {
        g_managed.store(false,std::memory_order_release);
        throw std::runtime_error(mcp_error);
    }
    if (!g_producer->start()) {
''')
    one('\tg_emucap_pad_active = true;\n','\tif(!emucap_rpcs3::native_mcp_input::requested())g_emucap_pad_active = true;\n')
    one('\t\t\ts.registers.emplace_back("journal.events", emucap_rpcs3::native_replay::events().size());\n',
        '\t\t\tconst auto journal_events=emucap_rpcs3::native_replay::events();\n'
        '\t\t\ts.registers.emplace_back("journal.events",journal_events.size());\n')
    one('if (!emucap_rpcs3::native_replay::events().empty()) {','if (!journal_events.empty()) {')
    one('const auto& last = emucap_rpcs3::native_replay::events().back();','const auto& last = journal_events.back();')
    return text


def apply(root):
    prepared = {}
    for rel, old, new, count in edits:
        text = prepared.get(rel)
        if text is None:
            text = (root / rel).read_text()
        assert text.count(old) == count, (rel, old[:70], text.count(old))
        prepared[rel] = text.replace(old, new)
    prepared[bridge]=_mcp_bridge(prepared[bridge])
    for rel, text in prepared.items():
        (root / rel).write_text(text)


if __name__ == '__main__':
    apply(Path.cwd())
