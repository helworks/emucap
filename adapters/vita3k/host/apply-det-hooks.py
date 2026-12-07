"""Exact, idempotent deterministic-scheduler hooks for Vita3K 92bda548.

Run after apply-hooks.py. The adapter remains the source of every patch; no reset required.
"""
from pathlib import Path
import shutil

HERE = Path(__file__).resolve().parent
ROOT = Path.cwd()
def edit(rel, old, new):
    p=ROOT / rel
    text=p.read_text()
    if new in text:
        return
    if text.count(old) != 1:
        raise RuntimeError(f'{rel}: expected one patch anchor, found {text.count(old)}: {old[:80]}')
    p.write_text(text.replace(old,new))
def include(rel):
    p=ROOT / rel
    text=p.read_text()
    if '#include <util/emucap_vita_scheduler.h>' not in text:
        i=text.index('#include')
        p.write_text(text[:i]+'#include <util/emucap_vita_scheduler.h>\n'+text[i:])

scheduler_source=HERE/'emucap_vita_scheduler.h'
scheduler_target=ROOT/'vita3k/util/include/util/emucap_vita_scheduler.h'
if not scheduler_target.exists() or scheduler_target.read_bytes()!=scheduler_source.read_bytes():
    shutil.copyfile(scheduler_source,scheduler_target)
# Migrate the first local preparation without resetting or discarding other local edits.
p=ROOT/'vita3k/kernel/src/thread.cpp'
t=p.read_text()
u=t.replace('    emucap_vita::scheduler().retire(id);\n}\n\n// What a ForVM',
            '    if (top_level) emucap_vita::scheduler().retire(id);\n}\n\n// What a ForVM')
if t!=u: p.write_text(u)
p=ROOT/'vita3k/interface.cpp'
t=p.read_text()
u=t.replace('    if (emucap_vita::scheduler().enabled()) start_sync_thread(emuenv);\n    if (main_thread',
            '    if (emucap_vita::scheduler().enabled()) {\n        emucap_vita::scheduler().ready(main_thread->id, priority);\n        start_sync_thread(emuenv);\n    }\n    if (main_thread')
if t!=u: p.write_text(u)
p=ROOT/'vita3k/modules/SceGxm/SceGxm.cpp'
t=p.read_text()
u=t.replace('callback->start_at(emuenv.gxm.params.displayQueueCallback.address(), 0, Ptr<void>{}, false)',
            'callback->start_scheduled_callback(emuenv.gxm.params.displayQueueCallback.address(), address)')
u=u.replace('        // start_at writes its first argument from arglen/argp; callbackData is one pointer.\n        // The callback cannot run until this owner relinquishes the token below.\n        write_reg(*callback->cpu, 0, address);',
            '        // The callback was enrolled synchronously and owns its own CPU/TLS context.')
if t!=u: p.write_text(u)
thread='vita3k/kernel/src/thread.cpp'
include(thread)
edit(thread,'    status = ThreadStatus::running;\n    status_cond.notify_one();',
     '    status = ThreadStatus::running;\n    emucap_vita::scheduler().ready(id, priority);\n    status_cond.notify_one();')
edit(thread,'    bool guest_returned = false;',
     '    bool guest_returned = false;\n    std::optional<emucap_vita::Turn> emucap_turn;')
edit(thread,'        if (status != ThreadStatus::running) {\n            status_cond.wait',
     '        if (status != ThreadStatus::running) {\n            emucap_vita::scheduler().retire(id);\n            emucap_turn.reset();\n            status_cond.wait')
edit(thread,'        // Fire the thread-start event once per start.',
     '        if (!emucap_turn) {\n            lock.unlock();\n            emucap_turn.emplace(id);\n            lock.lock();\n        }\n\n        // Fire the thread-start event once per start.')
edit(thread,'            wait_while_held(lock, last_stop);',
     '            if (!emucap_turn) {\n                lock.unlock();\n                emucap_turn.emplace(id);\n                lock.lock();\n            }\n            wait_while_held(lock, last_stop);')
edit(thread,'                guest_returned = true;\n            }\n        }\n    }\n}',
     '                guest_returned = true;\n            }\n            // Keep ownership through thread exit cleanup and end callbacks.\n            if (!guest_returned && !exiting())\n                emucap_turn.reset();\n        }\n    }\n    if (top_level) emucap_vita::scheduler().retire(id);\n}')
edit(thread,'    std::unique_lock<std::mutex> thread_lock(mutex);\n\n    // save the current context',
     '    emucap_vita::Turn emucap_callback_turn(id);\n    std::unique_lock<std::mutex> thread_lock(mutex);\n\n    // save the current context')
edit(thread,'    priority = new_priority;\n',
     '    priority = new_priority;\n    emucap_vita::scheduler().priority(id, new_priority);\n')
edit(thread,'    bool satisfied = true;\n    if (deadline == Deadline::max())',
     '''    bool satisfied = true;
    if (emucap_vita::scheduler().enabled()) {
        auto &scheduler = emucap_vita::scheduler();
        // The predicate is checked under the thread lock before relinquishing the token.
        if (!woken()) {
            const auto nesting = scheduler.block(id, emucap_vita::deadline_us(deadline));
            lock.unlock();
            scheduler.restore(id, nesting);
            lock.lock();
            satisfied = !scheduler.expired(id);
        }
    } else if (deadline == Deadline::max())''')
edit(thread,'    wake_pending = true;\n    wait_cv.notify_all();',
     '    wake_pending = true;\n    emucap_vita::scheduler().wake(id);\n    wait_cv.notify_all();')
edit(thread,'    ++notified_callbacks;\n    wait_cv.notify_all();',
     '    ++notified_callbacks;\n    if (callback_ends_wait()) emucap_vita::scheduler().wake(id);\n    wait_cv.notify_all();')
edit(thread,'    // Wake if blocked in a wait\n    wait_cv.notify_all();',
     '    // Wake if blocked in a wait\n    emucap_vita::scheduler().wake(id);\n    wait_cv.notify_all();')
edit(thread,'    stop_point = where;\n    // The holds',
     '    stop_point = where;\n    const auto emucap_nesting = emucap_vita::scheduler().block(id);\n    // The holds')
edit(thread,'    if (status != ThreadStatus::running)\n        update_status(ThreadStatus::running);\n}',
     '    if (status != ThreadStatus::running)\n        update_status(ThreadStatus::running);\n    lock.unlock();\n    emucap_vita::scheduler().wake(id);\n    emucap_vita::scheduler().restore(id, emucap_nesting);\n    lock.lock();\n}')
# Native device waits must release all recursive guest ownership too. Completion is an event,
# never inferred from a host deadline. Its admission still needs device-specific ordering.
edit(thread,'    update_status(ThreadStatus::waiting);\n}\n\nvoid ThreadState::end_host_wait()',
     '    update_status(ThreadStatus::waiting);\n    emucap_host_nesting = emucap_vita::scheduler().block(id);\n}\n\nvoid ThreadState::end_host_wait()')
edit(thread,'void ThreadState::end_host_wait() {\n    const std::lock_guard',
     'void ThreadState::end_host_wait() {\n    emucap_vita::scheduler().wake(id);\n    emucap_vita::scheduler().restore(id, emucap_host_nesting);\n    const std::lock_guard')
edit('vita3k/kernel/include/kernel/thread/thread_state.h','    void begin_host_wait();',
     '    unsigned emucap_host_nesting = 0;\n    void begin_host_wait();')

# Every guest timeout comparison shares one virtual clock. Keep the upstream deadline type.
for rel in ['vita3k/kernel/include/kernel/thread/wait.h','vita3k/kernel/include/kernel/sync_primitives.h',
            'vita3k/kernel/src/sync_primitives.cpp','vita3k/modules/SceKernelThreadMgr/SceThreadmgr.cpp',
            'vita3k/ctrl/src/ctrl.cpp']:
    include(rel)
    p=ROOT/rel
    text=p.read_text().replace('std::chrono::steady_clock::now()', 'emucap_vita::now()')
    text=text.replace('std::chrono::high_resolution_clock::now().time_since_epoch()',
                      'std::chrono::microseconds(emucap_vita::clock_us())')
    if p.read_text()!=text: p.write_text(text)

cpu='vita3k/cpu/src/dynarmic_cpu.cpp'
include(cpu)
edit(cpu,'    void AddTicks(uint64_t ticks) override {}',
     '    uint64_t emucap_budget = 4096;\n    void AddTicks(uint64_t ticks) override {\n        if (!emucap_vita::scheduler().enabled()) return;\n        emucap_vita::scheduler().add_ticks(ticks);\n        emucap_budget = ticks >= emucap_budget ? 0 : emucap_budget - ticks;\n    }')
edit(cpu,'        return 1ull << 60;',
     '        return emucap_vita::scheduler().enabled() ? emucap_budget : 1ull << 60;')
edit(cpu,'    config.enable_cycle_counting = false;',
     '    config.enable_cycle_counting = emucap_vita::scheduler().enabled();')
edit(cpu,'int DynarmicCPU::run() {\n',
     'int DynarmicCPU::run() {\n    cb->emucap_budget = 4096;\n')
edit(cpu,'int DynarmicCPU::step() {\n',
     'int DynarmicCPU::step() {\n    cb->emucap_budget = 1;\n')

rtc='vita3k/rtc/src/rtc.cpp'
include(rtc)
edit(rtc,'    const auto now = std::chrono::high_resolution_clock::now();',
     '    if (emucap_vita::scheduler().enabled()) return emucap_vita::scheduler().now_us();\n    const auto now = std::chrono::high_resolution_clock::now();')
edit(rtc,'    return RTC_OFFSET + std::time(nullptr) * VITA_CLOCKS_PER_SEC - rtc_ticks_since_epoch();',
     '    if (emucap_vita::scheduler().enabled()) return RTC_OFFSET + 1700000000ULL * VITA_CLOCKS_PER_SEC;\n    return RTC_OFFSET + std::time(nullptr) * VITA_CLOCKS_PER_SEC - rtc_ticks_since_epoch();')
# RNG stream belongs to logical guest UID, not host TLS or random_device initialization.
for rel in ['vita3k/modules/SceLibKernel/SceLibRng.cpp','vita3k/modules/SceSblSsMgr/SceSblRng.cpp']:
    include(rel)
    edit(rel,'    thread_local std::random_device dev;',
         '''    if (emucap_vita::scheduler().enabled()) {
        static std::map<int, std::mt19937_64> streams;
        auto [it, inserted] = streams.try_emplace(thread_id, 0x5649544100000000ULL + uint32_t(thread_id));
        auto *bytes = reinterpret_cast<unsigned char *>(output);
        for (unsigned i = 0; i < size;) {
            const auto value = it->second();
            for (unsigned j = 0; j < 8 && i < size; ++j, ++i) bytes[i] = value >> (j * 8);
        }
        return SCE_KERNEL_OK;
    }
    thread_local std::random_device dev;''')

# Deterministic mode is experimental until device completion admission is verified.
print('deterministic scheduler hooks installed (runtime verification still required)')

display='vita3k/display/src/display.cpp'
include(display)
edit(display,'void (*g_emucap_vblank_hook)() = nullptr;',
     'void (*g_emucap_vblank_hook)() = nullptr;\nvoid (*g_emucap_entry_hook)() = nullptr;')
edit(display,'    while (!display.abort.load()) {\n',
     '    while (!display.abort.load()) {\n        if (emucap_vita::scheduler().enabled()) emucap_vita::scheduler().enter(-1);\n')
edit(display,'        const auto time_ms = std::chrono::duration_cast',
     '''        if (emucap_vita::scheduler().enabled()) {
            // Absolute rational vblank cadence; host work cannot alter guest frame count.
            const uint64_t next = ((display.vblank_count + 1) * 1000000ULL) / TARGET_FPS;
            emucap_vita::scheduler().block(-1, next);
            continue;
        }
        const auto time_ms = std::chrono::duration_cast''')
edit(display,'void start_sync_thread(EmuEnvState &emuenv) {\n',
     'void start_sync_thread(EmuEnvState &emuenv) {\n    if (emucap_vita::scheduler().enabled()) {\n        emucap_vita::scheduler().ready(-1, -1);\n        emucap_vita::scheduler().block(-1, 1000000ULL / TARGET_FPS);\n    }\n')
edit(display,'    abort = true;\n',
     '    abort = true;\n    emucap_vita::scheduler().wake(-1);\n')
interface='vita3k/interface.cpp'
include(interface)
edit(interface,'    // Run `module_start` export (entry point) of loaded libraries',
     '''    // True controlled entry: no module_start or main guest instruction has run.
    extern void (*g_emucap_entry_hook)();
    if (g_emucap_entry_hook) g_emucap_entry_hook();

    // Run `module_start` export (entry point) of loaded libraries''')
edit(interface,'    if (main_thread->start(param.size, Ptr<void>(param.attr), true) < 0) {',
     '    if (emucap_vita::scheduler().enabled()) {\n        emucap_vita::scheduler().ready(main_thread->id, priority);\n        start_sync_thread(emuenv);\n    }\n    if (main_thread->start(param.size, Ptr<void>(param.attr), true) < 0) {')
edit(interface,'    start_sync_thread(emuenv);\n\n',
     '    if (!emucap_vita::scheduler().enabled()) start_sync_thread(emuenv);\n\n')
# Artificial file-loading sleeps cannot determine guest scheduling.
rel='vita3k/modules/SceLibKernel/SceLibKernel.cpp'
include(rel)
edit(rel,'    if (emuenv.cfg.current_config.file_loading_delay > 0)',
     '    if (!emucap_vita::scheduler().enabled() && emuenv.cfg.current_config.file_loading_delay > 0)')

# Serialize guest submissions through an acknowledged GPU batch. During the native fence no
# guest owns the token and no guest deadline advances. GPU RAM writes finish before execution
# resumes, including polling guest code that never calls a notification wait.
rel='vita3k/renderer/include/renderer/commands.h'
edit(rel,'struct CommandList {\n','struct CommandList {\n    uint64_t emucap_ticket = 0;\n')
rel='vita3k/renderer/src/sync.cpp'
include(rel)
edit(rel,'    command_list.context = context;\n    state.command_buffer_queue.push(std::move(command_list));',
     '''    command_list.context = context;
    if (emucap_vita::scheduler().current()) {
        command_list.emucap_ticket = emucap_vita::next_render_ticket();
        const uint64_t ticket = command_list.emucap_ticket;
        emucap_vita::NativeFence fence;
        state.command_buffer_queue.push(std::move(command_list));
        emucap_vita::wait_render_ticket(ticket);
    } else {
        state.command_buffer_queue.push(std::move(command_list));
    }''')
rel='vita3k/renderer/src/batch.cpp'
include(rel)
edit(rel,'        process_batch(state, features, mem, config, *cmd_list);',
     '        process_batch(state, features, mem, config, *cmd_list);\n        emucap_vita::complete_render_ticket(cmd_list->emucap_ticket);')
edit(rel,'void stop_render_thread(State &state) {\n',
     'void stop_render_thread(State &state) {\n    emucap_vita::abort_render_waits();\n')

# A deterministic GXM callback is enrolled by the submitting guest, never by a racing host
# worker. The submitting guest blocks on the callback thread's actual end event.
rel='vita3k/modules/SceGxm/SceGxm.cpp'
include(rel)
edit(rel,'    emuenv.gxm.display_host_thread = std::thread(display_entry_thread, std::ref(emuenv));',
     '    if (!emucap_vita::scheduler().enabled())\n        emuenv.gxm.display_host_thread = std::thread(display_entry_thread, std::ref(emuenv));')
edit(rel,'    emuenv.gxm.display_queue.push(display_callback);',
     '    if (!emucap_vita::scheduler().enabled()) emuenv.gxm.display_queue.push(display_callback);')
edit(rel,'    if (emuenv.gxm.params.displayQueueMaxPendingCount == 1)\n',
     '''    if (emucap_vita::scheduler().enabled()) {
        {
            emucap_vita::NativeFence fence(thread_id);
            if (renderer::wishlist(oldBufferSync, display_callback.old_sync_timestamp) == renderer::SyncWaitResult::Shutdown)
                return RET_ERROR(SCE_GXM_ERROR_DRIVER);
            if (oldBufferSync != newBufferSync && renderer::wishlist(newBufferSync, display_callback.new_sync_timestamp) == renderer::SyncWaitResult::Shutdown)
                return RET_ERROR(SCE_GXM_ERROR_DRIVER);
        }
        const auto callback = emuenv.kernel.get_thread(emuenv.gxm.display_queue_thread);
        const auto caller = emuenv.kernel.get_thread(thread_id);
        emuenv.display.predicting = display_callback.frame_predicted;
        emuenv.display.current_sync_object = display_callback.new_sync.address();
        if (!callback || !caller || callback->start_scheduled_callback(emuenv.gxm.params.displayQueueCallback.address(), address) < 0)
            return RET_ERROR(SCE_GXM_ERROR_DRIVER);
        // The callback was enrolled synchronously and owns its own CPU/TLS context.
        (void)callback->wait_for_thread_end(caller, nullptr, Deadline::max(), false);
        renderer::subject_done(oldBufferSync, display_callback.old_sync_timestamp + 1);
        if (oldBufferSync != newBufferSync)
            renderer::subject_done(newBufferSync, display_callback.new_sync_timestamp + 1);
        free(emuenv.mem, address);
    }
    if (emuenv.gxm.params.displayQueueMaxPendingCount == 1)
''')

# Deterministic audio is a timed null sink: sample duration is guest time and the host device
# consumes no guest-visible callbacks. A physical audio device cannot pace execution.
rel='vita3k/modules/SceAudio/SceAudio.cpp'
include(rel)
edit(rel,'    // is it really useful to update the thread status?',
     '''    if (emucap_vita::scheduler().enabled()) {
        const auto duration = std::chrono::microseconds(prt->len_microseconds);
        const auto result = thread->delay_until(emucap_vita::now() + duration, false);
        return result ? prt->len : 0;
    }
    // is it really useful to update the thread status?''')
edit(rel,'    int samples_available = emuenv.audio.get_rest_sample(*prt);',
     '    int samples_available = emucap_vita::scheduler().enabled() ? 0 : emuenv.audio.get_rest_sample(*prt);')

# Filesystem metadata is part of the reproducible machine profile, not the host copy operation.
rel='vita3k/io/src/io.cpp'
include(rel)
edit(rel,'    // report regular files as readable but not executable',
     '''    if (emucap_vita::scheduler().enabled()) {
        last_access_time_ticks = creation_time_ticks = last_modification_time_ticks =
            RTC_OFFSET + 1700000000ULL * VITA_CLOCKS_PER_SEC;
    }
    // report regular files as readable but not executable''')

# Tag each actual render/readback pair. This is an event acknowledgement, never a host delay.
rel='vita3k/renderer/src/batch.cpp'
edit(rel,'struct FeatureState;\n',
     'struct FeatureState;\nvoid (*g_emucap_render_begin_hook)() = nullptr;\n')
if 'if (g_emucap_render_begin_hook) g_emucap_render_begin_hook();' not in Path(rel).read_text():
    edit(rel,'        state.render_frame(display, gxm, mem);\n        state.swap_window();\n        state.async_flip_requested',
         '        if (g_emucap_render_begin_hook) g_emucap_render_begin_hook();\n        state.render_frame(display, gxm, mem);\n        state.swap_window();\n        state.async_flip_requested')

# Managed replay has neutral analog axes unless explicit analog input is implemented.
rel='vita3k/ctrl/src/ctrl.cpp'
edit(rel,'    if (port == 1 && g_emucap_ctrl_engaged.load(std::memory_order_acquire))\n        buttons = g_emucap_ctrl_buttons.load(std::memory_order_acquire);',
     '    if (port == 1 && g_emucap_ctrl_engaged.load(std::memory_order_acquire)) {\n        buttons = g_emucap_ctrl_buttons.load(std::memory_order_acquire);\n        if (emucap_vita::scheduler().enabled()) axes.fill(0);\n    }')

# Start a display callback on its logical thread before yielding the submitting guest.
edit('vita3k/kernel/include/kernel/thread/thread_state.h',
     '    uint32_t run_guest_function(Address callback_address, SceSize args = 0, const Ptr<void> argp = Ptr<void>{});',
     '    uint32_t run_guest_function(Address callback_address, SceSize args = 0, const Ptr<void> argp = Ptr<void>{});\n    int start_scheduled_callback(Address entry, Address data);')
edit('vita3k/kernel/src/thread.cpp',
     'uint32_t ThreadState::run_guest_function(Address callback_address, SceSize args, const Ptr<void> argp) {',
     'int ThreadState::start_scheduled_callback(Address entry, Address data) {\n    assert(emucap_vita::scheduler().current());\n    const int result = start_at(entry, 0, Ptr<void>{}, false);\n    if (result >= 0) write_reg(*cpu, 0, data);\n    return result;\n}\n\nuint32_t ThreadState::run_guest_function(Address callback_address, SceSize args, const Ptr<void> argp) {')

# GXM opaque native objects contain host pointers, vectors, mutexes and std::function state.
# Keep their payloads on the host behind their original guest handles. Guest byte reads and
# the complete allocated-RAM witness still read every actual guest byte without masking.
source=HERE/'emucap_vita_opaque.h'
target=ROOT/'vita3k/util/include/util/emucap_vita_opaque.h'
if not target.exists() or target.read_bytes()!=source.read_bytes(): shutil.copyfile(source,target)
rel='vita3k/renderer/include/renderer/gxm_types.h'
edit(rel,'#include <mem/ptr.h>','#include <mem/ptr.h>\n#include <util/emucap_vita_opaque.h>')
edit(rel,'struct GxmContextState {','EMUCAP_VITA_OPAQUE(SceGxmSyncObject)\n\nstruct GxmContextState {')
edit(rel,'struct SceGxmNotification {','EMUCAP_VITA_OPAQUE(SceGxmFragmentProgram)\n\nstruct SceGxmNotification {')
edit(rel,'struct SceGxmPrecomputedDraw {','EMUCAP_VITA_OPAQUE(SceGxmVertexProgram)\n\nstruct SceGxmPrecomputedDraw {')
rel='vita3k/modules/SceGxm/SceGxm.cpp'
edit(rel,'// the size of the context on a PS Vita is 2048 bytes',
     'EMUCAP_VITA_OPAQUE(SceGxmContext)\n\n// the size of the context on a PS Vita is 2048 bytes')
edit(rel,'static int destroy_gxm_render_target(EmuEnvState &emuenv, SceGxmRenderTarget *render_target,',
     'EMUCAP_VITA_OPAQUE(SceGxmRenderTarget)\n\nstatic int destroy_gxm_render_target(EmuEnvState &emuenv, SceGxmRenderTarget *render_target,')
edit(rel,'// clang-format off\nstatic const size_t size_mask_gxp',
     'EMUCAP_VITA_OPAQUE(SceGxmShaderPatcher)\n\n// clang-format off\nstatic const size_t size_mask_gxp')
edit(rel,'        renderer::Command *new_command = nullptr;\n',
     '''        if (emucap_vita::scheduler().enabled()) {
            // Native command payloads include host pointers. Preserve the reserved guest
            // buffer but allocate these implementation objects outside guest RAM.
            auto *command = new renderer::Command;
            command->flags |= renderer::Command::FLAG_FROM_HOST;
            return command;
        }
        renderer::Command *new_command = nullptr;
''')
# Migrate the original local destructor-before-argument-capture patch without a reset.
p=ROOT/rel
t=p.read_text()
u=t.replace('    if (emucap_vita::scheduler().enabled()) data.get(emuenv.mem)->~T();\n','')
if t!=u: p.write_text(u)
edit(rel,'    free_callbacked(emuenv, thread_id, shaderPatcher, data.address());',
     '''    if (emucap_vita::scheduler().enabled()) {
        emucap_vita::destroy_opaque(data.get(emuenv.mem), shaderPatcher->params, [&](const auto &params) {
            if (!params.hostFreeCallback) LOG_ERROR("Empty hostFreeCallback");
            const auto thread = emuenv.kernel.get_thread(thread_id);
            thread->run_callback(params.hostFreeCallback.address(), { params.userData.address(), data.address() });
        });
    } else {
        free_callbacked(emuenv, thread_id, shaderPatcher, data.address());
    }''')
