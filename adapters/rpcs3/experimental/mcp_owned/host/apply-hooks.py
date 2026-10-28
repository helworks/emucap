"""Apply the emucap hook edits to an RPCS3 checkout (run from its root)."""
from pathlib import Path


def edit(rel, old, new, count=1):
    p = Path(rel)
    t = p.read_text()
    assert t.count(old) == count, (rel, old[:70], t.count(old))
    p.write_text(t.replace(old, new))


edit("rpcs3/Emu/RSX/RSXThread.h",
     "\tpublic:\n\t\tatomic_t<u64> new_get_put = u64{umax};\n",
     "\tpublic:\n\t\t// emucap: arm RPCS3's pause-after-N-flips frame advance.\n"
     "\t\tvoid emucap_pause_after_flips(u32 count) { m_pause_after_x_flips = count; }\n\n"
     "\t\tatomic_t<u64> new_get_put = u64{umax};\n")
edit("rpcs3/Emu/RSX/RSXThread.cpp",
     "\t\tif (info.emu_flip)\n\t\t{\n\t\t\tperformance_counters.sampled_frames++;\n",
     "\t\tif (info.emu_flip)\n\t\t{\n\t\t\tperformance_counters.sampled_frames++;\n"
     "\t\t\temucap_rpcs3_on_flip(this, info.buffer);\n")
edit("rpcs3/Emu/RSX/RSXThread.cpp",
     "#include <unordered_set>\n",
     "#include <unordered_set>\n\n#include \"Emu/emucap/emucap_rpcs3.h\"\n")
edit("rpcs3/Emu/Cell/Modules/cellPad.cpp",
     "\t\tif (d1_initial != output.button[CELL_PAD_BTN_OFFSET_DIGITAL1] || d2_initial != output.button[CELL_PAD_BTN_OFFSET_DIGITAL2])\n",
     "\t\t// emucap: the Control MCP owns port 0 digital buttons while its producer is connected.\n"
     "\t\tconst auto emucap_input = emucap_rpcs3_read_input_tuple();\n"
     "\t\tif (port_no == 0 && emucap_input.active)\n\t\t{\n"
     "\t\t\toutput.button[CELL_PAD_BTN_OFFSET_DIGITAL1] = static_cast<u16>(emucap_input.digital1);\n"
     "\t\t\toutput.button[CELL_PAD_BTN_OFFSET_DIGITAL2] = static_cast<u16>(emucap_input.digital2);\n"
     "\t\t}\n\n"
     "\t\tif (d1_initial != output.button[CELL_PAD_BTN_OFFSET_DIGITAL1] || d2_initial != output.button[CELL_PAD_BTN_OFFSET_DIGITAL2])\n")
edit("rpcs3/Emu/Cell/Modules/cellPad.cpp",
     '#include "cellPad.h"\n',
     '#include "cellPad.h"\n#include "Emu/emucap/emucap_rpcs3.h"\n')
edit("rpcs3/rpcs3.cpp",
     "#include \"util/sysinfo.hpp\"\n",
     "#include \"util/sysinfo.hpp\"\n#include \"Emu/emucap/emucap_rpcs3.h\"\n")
edit("rpcs3/rpcs3.cpp",
     "\t\treturn gui_app->exec();\n",
     "\t\temucap_rpcs3_start(\"\");\n\t\treturn gui_app->exec();\n")
edit("rpcs3/rpcs3.cpp",
     "\treturn app->exec();\n",
     "\temucap_rpcs3_start(\"\");\n\treturn app->exec();\n")
edit("rpcs3/Emu/CMakeLists.txt",
     "add_library(rpcs3_emu STATIC\n",
     "add_library(rpcs3_emu STATIC\n    emucap/emucap_rpcs3.cpp\n    emucap/emucap_producer.cpp\n")
print("ok")

edit("rpcs3/Emu/CMakeLists.txt",
     "add_library(rpcs3_emu STATIC\n",
     "set_source_files_properties(emucap/emucap_rpcs3.cpp emucap/emucap_producer.cpp PROPERTIES COMPILE_OPTIONS \"-w;-Wno-error;-fexceptions\")\n\nadd_library(rpcs3_emu STATIC\n")
print("cmake ok")

edit("rpcs3/Emu/RSX/RSXThread.cpp",
     "\t\t\tif (m_pause_after_x_flips && m_pause_after_x_flips-- == 1)\n\t\t\t{\n\t\t\t\tEmu.Pause();\n",
     "\t\t\tif (m_pause_after_x_flips && m_pause_after_x_flips-- == 1)\n\t\t\t{\n"
     "\t\t\t\t// emucap: a frame-advance stop, without the resume message overlay.\n"
     "\t\t\t\tEmu.Pause(false, false);\n")
print("pause ok")

HDR = '#include "Emu/emucap/emucap_rpcs3.h"\n'

# ---- lifecycle (independent of the experimental deterministic mode) ----------------------------
edit("rpcs3/Emu/System.cpp", '#include "stdafx.h"\n', '#include "stdafx.h"\n' + HDR)
edit("rpcs3/Emu/System.cpp",
     "\t\t\tif (autostart)\n\t\t\t{\n\t\t\t\tRun(true);\n",
     "\t\t\tif (autostart && !emucap_rpcs3_start_frozen_requested())\n"
     "\t\t\t{\n\t\t\t\tRun(true);\n")
# IsReady is assigned before ppu_load_exec. Publish completion at the CLI
# BootGame return, after recursive loads and failure cleanup have finished.
edit("rpcs3/rpcs3.cpp",
     '\t\t\tif (const game_boot_result error = Emu.BootGame(path, "", false, config_mode, config_path); error != game_boot_result::no_errors)\n',
     '\t\t\tconst game_boot_result error = Emu.BootGame(path, "", false, config_mode, config_path);\n'
     '\t\t\temucap_rpcs3_boot_completed(error == game_boot_result::no_errors,\n'
     '\t\t\t\terror == game_boot_result::no_errors ? "" : fmt::format("RPCS3 boot failed: %s", error));\n'
     '\t\t\tif (error != game_boot_result::no_errors)\n')
# Cancel and join the producer before upstream aborts/destroys CPU/RSX objects.
edit("rpcs3/Emu/System.cpp",
     '\tsys_log.notice("Stopping emulator...");\n',
     '\temucap_rpcs3_stop();\n\n\tsys_log.notice("Stopping emulator...");\n')
# The RSX startup loop does not call test_stopped/check_state. Honour its separate
# pause handshake there too, including a pause before any RSX context exists.
edit("rpcs3/Emu/RSX/RSXThread.cpp",
     '\t\twhile (!rsx_thread_running || Emu.IsPausedOrReady())\n\t\t{\n',
     '\t\twhile (!rsx_thread_running || Emu.IsPausedOrReady())\n\t\t{\n'
     '\t\t\tif (external_interrupt_lock) wait_pause();\n')


print("lifecycle ok")

# ---- audited cooperative quiescence -----------------------------------------------------------
# No CPU header/PPUFunction changes: post-HLE test_stopped already reaches check_state
# after sys_fs_read releases its file mutex. Native cpu_flag::wait is never an ack.
edit("rpcs3/Emu/CPU/CPUThread.cpp", '#include "CPUThread.h"\n', '#include "CPUThread.h"\n' + HDR)
edit("rpcs3/Emu/CPU/CPUThread.cpp",
     'void cpu_thread::operator()()\n{\n',
     'void cpu_thread::operator()()\n{\n'
     '\temucap_rpcs3::ThreadActor emucap_actor(get_class() == thread_class::rsx ? nullptr : emucap_rpcs3_pause_coordinator());\n'
     '\tif (!emucap_actor) return;\n')
# Genuine stopped CPU wait, not an HLE cpu_flag::wait or an in-flight host I/O call.
edit("rpcs3/Emu/CPU/CPUThread.cpp",
     '\t\tstate.wait(state0);\n',
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) break;\n'
     '\t\tstate.wait(state0);\n'
     '\t\tif (!emucap_wait.finish()) break;\n')
# Actual debug park only. A pre-existing native pause can be acknowledged, while the
# wakeup is prevented from consuming further flags until the coordinator resumes.
edit("rpcs3/Emu/CPU/CPUThread.cpp",
     '\t\t\tcpu_wait(state1);\n',
     '\t\t\tif (cpu_can_stop && state0 & (cpu_flag::dbg_global_pause + cpu_flag::dbg_pause))\n'
     '\t\t\t{\n'
     '\t\t\t\temucap_rpcs3::LogicalWait emucap_logical_wait;\n'
     '\t\t\t\tif (!emucap_rpcs3::ThreadActor::checkpoint()) return true;\n'
     '\t\t\t\tcpu_wait(state1);\n'
     '\t\t\t}\n'
     '\t\t\telse cpu_wait(state1);\n')

# VBlank is not a CPUThread. Preserve its pending stack when a queue is full.
edit("rpcs3/Emu/RSX/RSXThread.cpp",
     '\t\t{\n#ifdef __linux__\n\t\t\tconstexpr u32 host_min_quantum = 10;\n',
     '\t\t{\n'
     '\t\t\temucap_rpcs3::ThreadActor emucap_actor(emucap_rpcs3_pause_coordinator(), true);\n'
     '\t\t\tif (!emucap_actor) return;\n'
     '#ifdef __linux__\n\t\t\tconstexpr u32 host_min_quantum = 10;\n')
edit("rpcs3/Emu/RSX/RSXThread.cpp",
     '\t\t\twhile (!is_stopped() && !unsent_gcm_events && thread_ctrl::state() != thread_state::aborting)\n\t\t\t{\n',
     '\t\t\twhile (!is_stopped() && !unsent_gcm_events && thread_ctrl::state() != thread_state::aborting)\n\t\t\t{\n'
     '\t\t\t\tif (!emucap_rpcs3::ThreadActor::checkpoint()) return;\n')
edit("rpcs3/Emu/RSX/RSXThread.cpp",
     '\t\t\t\t\twhile (Emu.IsPaused() && !is_stopped())\n\t\t\t\t\t{\n',
     '\t\t\t\t\twhile (Emu.IsPaused() && !is_stopped())\n\t\t\t\t\t{\n'
     '\t\t\t\t\t\tif (!emucap_rpcs3::ThreadActor::checkpoint()) return;\n')
edit("rpcs3/Emu/Cell/lv2/sys_rsx.cpp", '#include "sys_rsx.h"\n', '#include "sys_rsx.h"\n' + HDR)
edit("rpcs3/Emu/Cell/lv2/sys_rsx.cpp",
     '\twhile (error + 0u == CELL_EBUSY)\n\t{\n',
     '\twhile (error + 0u == CELL_EBUSY)\n\t{\n'
     '\t\t// Auxiliary VBlank producer: sys_event_port_send has released its locks.\n'
     '\t\tif (!emucap_rpcs3::ThreadActor::checkpoint_auxiliary()) return false;\n')

# Event wait after queue registration and notify/IDM/mutex scopes ended. Acquire run
# permission before consuming the signal, even when native debug pause is already set.
edit("rpcs3/Emu/Cell/lv2/sys_event.cpp", '#include "sys_event.h"\n', '#include "sys_event.h"\n' + HDR)
edit("rpcs3/Emu/Cell/lv2/sys_event.cpp",
     '\t// If cancelled, gpr[3] will be non-zero. Other registers must contain event data.\n'
     '\twhile (auto state = +ppu.state)\n\t{\n',
     '\t// If cancelled, gpr[3] will be non-zero. Other registers must contain event data.\n'
     '\twhile (true)\n\t{\n'
     '\t\tif (!emucap_rpcs3::ThreadActor::checkpoint()) return {};\n'
     '\t\tconst auto state = +ppu.state;\n'
     '\t\tif (!state) break;\n')
# Only the indefinite logical wait is covered here. Timed wait internals consume
# notify/timeout state; do not incorrectly declare that whole call safe.
edit("rpcs3/Emu/Cell/lv2/sys_event.cpp",
     '\t\telse\n\t\t{\n\t\t\tppu.state.wait(state);\n\t\t}\n\t}\n\n\treturn not_an_error(ppu.gpr[3]);\n',
     '\t\telse\n\t\t{\n'
     '\t\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\t\tif (!emucap_wait) return {};\n'
     '\t\t\tppu.state.wait(state);\n'
     '\t\t\tif (!emucap_wait.finish()) return {};\n'
     '\t\t}\n\t}\n\n\treturn not_an_error(ppu.gpr[3]);\n')

# Registered native timer worker: the scheduled timers are stable while this
# particular notification wait sleeps. Reacquire permission before inspecting time.
edit("rpcs3/Emu/Cell/lv2/sys_timer.cpp", '#include "sys_timer.h"\n', '#include "sys_timer.h"\n' + HDR)
edit("rpcs3/Emu/Cell/lv2/sys_timer.cpp",
     'void lv2_timer_thread::operator()()\n{\n',
     'void lv2_timer_thread::operator()()\n{\n'
     '\temucap_rpcs3::ThreadActor emucap_actor(emucap_rpcs3_pause_coordinator(), true);\n'
     '\tif (!emucap_actor) return;\n')
edit("rpcs3/Emu/Cell/lv2/sys_timer.cpp",
     '\t\tthread_ctrl::wait_for(sleep_time);\n',
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return;\n'
     '\t\tthread_ctrl::wait_for(sleep_time);\n'
     '\t\tif (!emucap_wait.finish()) return;\n')
print("cooperative pause hooks ok")

# PPU cpu_wait flushes reservation notifications before sleeping: only the final
# state.wait is safe. A virtual cpu_wait call as a whole is active work.
for rel, old in (
    ("rpcs3/Emu/CPU/CPUThread.cpp", "\tstate.wait(old);\n"),
    ("rpcs3/Emu/Cell/PPUThread.cpp", "\tstate.wait(old);\n"),
):
    if "PPUThread" in rel:
        edit(rel, '#include "PPUThread.h"\n', '#include "PPUThread.h"\n' + HDR)
    edit(rel, old,
         '\tif (emucap_rpcs3::LogicalWait::active())\n\t{\n'
         '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
         '\t\tif (!emucap_wait) return;\n'
         '\t\tstate.wait(old);\n'
         '\t\tif (!emucap_wait.finish()) return;\n'
         '\t}\n\telse state.wait(old);\n')

# Idle PPU command queue: no creator/IDM locks remain on this CPU task stack.
# Freeze before exchanging a command, and before clearing its wake notification.
edit("rpcs3/Emu/Cell/PPUThread.cpp",
     'cmd64 ppu_thread::cmd_wait()\n{\n\twhile (true)\n\t{\n',
     'cmd64 ppu_thread::cmd_wait()\n{\n\twhile (true)\n\t{\n'
     '\t\tif (!emucap_rpcs3::ThreadActor::checkpoint()) return {};\n')
edit("rpcs3/Emu/Cell/PPUThread.cpp", '\t\tthread_ctrl::wait_on(cmd_notify, 0);\n',
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return {};\n'
     '\t\tthread_ctrl::wait_on(cmd_notify, 0);\n'
     '\t\tif (!emucap_wait.finish()) return {};\n')

# Join has released IDM/notify scopes. Joining a native worker does not consume
# its guest exit result; permission is reacquired before reading registers/cleanup.
edit("rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp", '#include "sys_ppu_thread.h"\n',
     '#include "sys_ppu_thread.h"\n' + HDR)
edit("rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp", '\t// Wait for cleanup\n\t(*thread.ptr)();\n',
     '\t// Wait for cleanup without consuming its guest result while frozen.\n'
     '\t{\n\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return {};\n'
     '\t\t(*thread.ptr)();\n'
     '\t\tif (!emucap_wait.finish()) return {};\n\t}\n')

# Only verified event/sleep callers opt in. Other wait_timeout callers may hold
# locks, so they remain active. Checkpoint before inspecting signal/timeout state.
edit("rpcs3/Emu/Cell/lv2/sys_event.cpp",
     '\t\t\tif (lv2_obj::wait_timeout(timeout, &ppu))\n',
     '\t\t\temucap_rpcs3::LogicalWait emucap_logical_wait;\n'
     '\t\t\tif (lv2_obj::wait_timeout(timeout, &ppu))\n')
edit("rpcs3/Emu/Cell/lv2/sys_timer.cpp",
     '\t\tif (!lv2_obj::wait_timeout(sleep_time, &ppu, true, true))\n',
     '\t\temucap_rpcs3::LogicalWait emucap_logical_wait;\n'
     '\t\tif (!lv2_obj::wait_timeout(sleep_time, &ppu, true, true))\n')
edit("rpcs3/Emu/Cell/lv2/lv2.cpp", '#include "stdafx.h"\n', '#include "stdafx.h"\n' + HDR)
edit("rpcs3/Emu/Cell/lv2/lv2.cpp", '\t\tthread_ctrl::wait_on(state, old_state, timeout);\n',
     '\t\tif (emucap_rpcs3::LogicalWait::active())\n\t\t{\n'
     '\t\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\t\tif (!emucap_wait) return;\n'
     '\t\t\tthread_ctrl::wait_on(state, old_state, timeout);\n'
     '\t\t\temucap_wait.finish();\n'
     '\t\t}\n\t\telse thread_ctrl::wait_on(state, old_state, timeout);\n')
edit("rpcs3/Emu/Cell/lv2/lv2.cpp", '\tfor (;; old_state = state)\n\t{\n',
     '\tfor (;; old_state = state)\n\t{\n'
     '\t\tif (emucap_rpcs3::LogicalWait::active() && !emucap_rpcs3::ThreadActor::checkpoint()) return false;\n')

# ---- audited zombie exit ---------------------------------------------------------------
# _sys_ppu_thread_exit has released its IDM, notify and scheduler-lock scopes.
# Check before observing join completion, including the first/non-waiting iteration.
edit("rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp",
     '\twhile (ppu.joiner == ppu_join_status::zombie)\n\t{\n',
     '\twhile (true)\n\t{\n'
     '\t\tif (!emucap_rpcs3::ThreadActor::checkpoint()) return;\n'
     '\t\tif (ppu.joiner != ppu_join_status::zombie) break;\n')
# Only the passive native notification wait is safe. Reacquire permission before
# rereading joiner, aborting the guest syscall or deallocating the exiting PPU stack.
edit("rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp",
     '\t\tthread_ctrl::wait_on(ppu.joiner, ppu_join_status::zombie);\n',
     '\t\temucap_rpcs3::SafeWait emucap_wait;\n'
     '\t\tif (!emucap_wait) return;\n'
     '\t\tthread_ctrl::wait_on(ppu.joiner, ppu_join_status::zombie);\n'
     '\t\tif (!emucap_wait.finish()) return;\n')
