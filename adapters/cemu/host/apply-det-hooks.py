"""Apply the emucap deterministic-mode edits to a Cemu checkout (run from its root).

Every edit is gated on emucap_det_enabled() (EMUCAP_DETERMINISTIC), so an unmanaged Cemu built
from this tree behaves like upstream. See src/Cafe/emucap/emucap_cemu_det.cpp for the design.
"""
from pathlib import Path

INC = '#include "Cafe/emucap/emucap_cemu_det.h"\n'


def edit(rel, old, new, count=1):
    p = Path(rel)
    t = p.read_text()
    assert t.count(old) == count, (rel, old[:70], t.count(old))
    p.write_text(t.replace(old, new))


def include_after(rel, anchor):
    edit(rel, anchor, anchor + INC)


# ---- CPU: single-core interpreter, instruction-counted time ------------------------------------
include_after("src/config/ActiveSettings.cpp", '#include "config/LaunchSettings.h"\n')
edit("src/config/ActiveSettings.cpp",
     "CPUMode ActiveSettings::GetCPUMode()\n{\n",
     "CPUMode ActiveSettings::GetCPUMode()\n{\n"
     "\t// emucap: deterministic mode runs every guest thread on one scheduler thread, interpreted.\n"
     "\tif (emucap_det_enabled())\n\t\treturn CPUMode::SinglecoreInterpreter;\n")

include_after("src/Cafe/HW/Espresso/Interpreter/PPCInterpreterImpl.cpp",
              '#include "Cafe/HW/Espresso/Debugger/GDBStub.h"\n')
edit("src/Cafe/HW/Espresso/Interpreter/PPCInterpreterImpl.cpp",
     "void PPCInterpreterSlim_executeInstruction(PPCInterpreter_t* hCPU)\n{\n",
     "void PPCInterpreterSlim_executeInstruction(PPCInterpreter_t* hCPU)\n{\n"
     "\tg_emucap_det_instructions++; // emucap: guest time base in deterministic mode\n")

include_after("src/Cafe/HW/Espresso/Interpreter/PPCInterpreterMain.cpp",
              '#include "Cafe/HW/Espresso/Debugger/Debugger.h"\n')
edit("src/Cafe/HW/Espresso/Interpreter/PPCInterpreterMain.cpp",
     "uint64 PPCInterpreter_getMainCoreCycleCounter()\n{\n",
     "uint64 PPCInterpreter_getMainCoreCycleCounter()\n{\n"
     "\tif (emucap_det_enabled())\n\t\treturn emucap_det_cycles();\n")

# IOSU replies at the sending instruction: settle IOSU after every HLE call.
include_after("src/Cafe/HW/Espresso/Interpreter/PPCInterpreterHLE.cpp", '#include "PPCInterpreterHelper.h"\n')
edit("src/Cafe/HW/Espresso/Interpreter/PPCInterpreterHLE.cpp",
     "\t\tcemu_assert(hleCall);\n\t\thleCall(hCPU);\n",
     "\t\tcemu_assert(hleCall);\n\t\thleCall(hCPU);\n"
     "\t\tif (emucap_det_enabled())\n\t\t\temucap_det_after_hle();\n")

# A guest IPC request is serviced before the submitting HLE call continues (a synchronous
# request then never races its own OSWaitEvent against the IOSU thread).
include_after("src/Cafe/OS/libs/coreinit/coreinit_IPC.cpp", '#include "Cafe/IOSU/kernel/iosu_kernel.h"\n')
edit("src/Cafe/OS/libs/coreinit/coreinit_IPC.cpp",
     "\t\t\tiosu::kernel::IPCSubmitFromCOS(ipcDriver.coreIndex, &res->resourcePtr->commandBody);\n",
     "\t\t\tiosu::kernel::IPCSubmitFromCOS(ipcDriver.coreIndex, &res->resourcePtr->commandBody);\n"
     "\t\t\tif (emucap_det_enabled() && !__OSHasSchedulerLock())\n\t\t\t\temucap_det_ios_settle();\n")

# Fixed RTC origin.
include_after("src/Cafe/CafeSystem.cpp", '#include "Cafe/OS/common/OSCommon.h"\n')
edit("src/Cafe/CafeSystem.cpp",
     "\tuint64 secondsSince2000_UTC = (uint64)(time(NULL) - 946684800);\n"
     "\tppcCyclesSince2000_UTC = secondsSince2000_UTC * (uint64)ESPRESSO_CORE_CLOCK;\n"
     "\ttime_t theTime = (time(NULL) - 946684800);\n",
     "\tconst time_t emucapNow = emucap_det_enabled() ? (time_t)emucap_det_unix_time() : time(NULL);\n"
     "\tuint64 secondsSince2000_UTC = (uint64)(emucapNow - 946684800);\n"
     "\tppcCyclesSince2000_UTC = secondsSince2000_UTC * (uint64)ESPRESSO_CORE_CLOCK;\n"
     "\ttime_t theTime = (emucapNow - 946684800);\n")

# ---- Scheduler pass: the CPU-side sync point and the controlled start -------------------------
include_after("src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp",
              '#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"\n')
edit("src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp",
     "\tvoid __OSCheckSystemEvents()\n\t{\n",
     "\tvoid __OSCheckSystemEvents()\n\t{\n"
     "\t\t// emucap: deterministic mode syncs IOSU, vsync and the GPU here, at every scheduler pass.\n"
     "\t\tif (emucap_det_enabled())\n\t\t{\n"
     "\t\t\tbool idle = true;\n"
     "\t\t\tfor (sint32 i = 0; i < Espresso::CORE_COUNT; i++)\n"
     "\t\t\t\tidle = idle && g_coreRunQueueThreadCount[i].isZero();\n"
     "\t\t\temucap_det_cpu_sync(idle);\n\t\t}\n")
edit("src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp",
     "\t\tg_idleLoopFiber[t_assignedCoreIndex] = new Fiber(__OSThreadCoreIdle, nullptr, nullptr);\n",
     "\t\tg_idleLoopFiber[t_assignedCoreIndex] = new Fiber(__OSThreadCoreIdle, nullptr, nullptr);\n"
     "\t\t// emucap: the pre-first-instruction boundary (start_frozen parks here).\n"
     "\t\tif (emucap_det_enabled())\n\t\t\temucap_cemu_entry();\n")
edit("src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp", INC, INC + '#include "Cafe/emucap/emucap_cemu.h"\n')

# ---- GPU lockstep -----------------------------------------------------------------------------
include_after("src/Cafe/HW/Latte/Core/LatteTiming.cpp", '#include "Cafe/CafeSystem.h"\n')
edit("src/Cafe/HW/Latte/Core/LatteTiming.cpp",
     "void LatteTiming_HandleTimedVsync()\n{\n",
     "void LatteTiming_HandleTimedVsync()\n{\n"
     "\t// emucap: every caller is a GPU wait point; end the GPU turn there. Vsync comes from\n"
     "\t// emulated time at the start of the next turn.\n"
     "\tif (emucap_det_enabled())\n\t{\n\t\temucap_det_gpu_yield();\n\t\treturn;\n\t}\n")

include_after("src/Cafe/HW/Latte/Core/LatteThread.cpp", '#include "Cafe/GraphicPack/GraphicPack2.h"\n')
edit("src/Cafe/HW/Latte/Core/LatteThread.cpp",
     "\tgxRingBufferReadPtr = gx2WriteGatherPipe.gxRingBuffer;\n\tLatteCP_ProcessRingbuffer();\n",
     "\tgxRingBufferReadPtr = gx2WriteGatherPipe.gxRingBuffer;\n"
     "\t// emucap: in deterministic mode the GPU only runs during turns the CPU grants.\n"
     "\tif (emucap_det_enabled())\n\t\temucap_det_gpu_register();\n"
     "\tLatteCP_ProcessRingbuffer();\n")

include_after("src/Cafe/HW/Latte/Core/LatteAsyncCommands.cpp", '#include "Cafe/HW/Latte/Core/LatteTexture.h"\n')
edit("src/Cafe/HW/Latte/Core/LatteAsyncCommands.cpp",
     "void LatteAsyncCommands_waitUntilAllProcessed()\n{\n",
     "void LatteAsyncCommands_waitUntilAllProcessed()\n{\n"
     "\t// emucap: the GPU only runs during turns, so hand it turns until the queue drained.\n"
     "\tif (emucap_det_enabled())\n\t{\n"
     "\t\twhile (LatteAsyncCommandQueue.empty() == false)\n\t\t\temucap_det_gpu_turn();\n"
     "\t\treturn;\n\t}\n")

include_after("src/Cafe/HW/Latte/Core/LatteQuery.cpp", '#include "Cafe/HW/Latte/Renderer/Renderer.h"\n')
edit("src/Cafe/HW/Latte/Core/LatteQuery.cpp",
     "\t\tuint64 numSamplesPassed;\n\t\tif (!queryObject->getResult(numSamplesPassed))\n\t\t\tbreak;\n",
     "\t\tuint64 numSamplesPassed;\n\t\tif (!queryObject->getResult(numSamplesPassed))\n\t\t{\n"
     "\t\t\t// emucap: results must not depend on how far the host GPU got; wait for them.\n"
     "\t\t\tif (!emucap_det_enabled())\n\t\t\t\tbreak;\n"
     "\t\t\tg_renderer->occlusionQuery_flush();\n"
     "\t\t\twhile (!queryObject->getResult(numSamplesPassed))\n\t\t\t\t;\n\t\t}\n")

include_after("src/Cafe/HW/Latte/Core/LatteTextureReadback.cpp", '#include "Cafe/HW/Latte/Core/LatteTexture.h"\n')
edit("src/Cafe/HW/Latte/Core/LatteTextureReadback.cpp",
     "void LatteTextureReadback_UpdateFinishedTransfers(bool forceFinish)\n{\n",
     "void LatteTextureReadback_UpdateFinishedTransfers(bool forceFinish)\n{\n"
     "\t// emucap: readback data reaches guest memory at a point fixed by the command stream.\n"
     "\tif (emucap_det_enabled())\n\t\tforceFinish = true;\n")

# ---- Audio: AX frames from emulated time ------------------------------------------------------
include_after("src/Cafe/OS/libs/snd_core/ax_out.cpp", '#include "config/CemuConfig.h"\n')
edit("src/Cafe/OS/libs/snd_core/ax_out.cpp", INC, INC + '#include "Cafe/OS/libs/coreinit/coreinit_Time.h"\n')
edit("src/Cafe/OS/libs/snd_core/ax_out.cpp",
     "\tvoid AXOut_update()\n\t{\n",
     "\tvoid AXOut_update()\n\t{\n"
     "\t\t// emucap: one AX frame every 3 ms of emulated time, independent of the host audio device.\n"
     "\t\tif (emucap_det_enabled())\n\t\t{\n"
     "\t\t\tconstexpr uint64 kPeriod = ESPRESSO_TIMER_CLOCK * 3 / 1000;\n"
     "\t\t\tstatic uint64 s_next = 0;\n"
     "\t\t\tconst uint64 now = coreinit::OSGetSystemTime();\n"
     "\t\t\tif (s_next == 0)\n\t\t\t\ts_next = now + kPeriod;\n"
     "\t\t\tif (now < s_next)\n\t\t\t\treturn;\n"
     "\t\t\ts_next += kPeriod;\n"
     "\t\t\tif (s_next <= now)\n\t\t\t\ts_next = now + kPeriod;\n"
     "\t\t\tif (snd_core::isInitialized() && numQueuedFramesSndGeneric == snd_core::getNumProcessedFrames())\n\t\t\t{\n"
     "\t\t\t\tsnd_core::AXIst_QueueFrame();\n"
     "\t\t\t\tnumQueuedFramesSndGeneric++;\n\t\t\t}\n"
     "\t\t\treturn;\n\t\t}\n")

# ---- IOSU: quiescence accounting and emulated-time timers -------------------------------------
K = "src/Cafe/IOSU/kernel/iosu_kernel.cpp"
include_after(K, '#include "util/highresolutiontimer/HighResolutionTimer.h"\n')
edit(K,
     "\t\t\tmsgQueue->numQueuedMessages += 1;\n\t\t\tmsgQueue->cv_recv.notify_one();\n\t\t\treturn IOS_ERROR_OK;\n",
     "\t\t\tmsgQueue->numQueuedMessages += 1;\n"
     "\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_ios_message_sent();\n"
     "\t\t\tmsgQueue->cv_recv.notify_one();\n\t\t\treturn IOS_ERROR_OK;\n")
edit(K,
     "\t\tIOS_ERROR IOS_ReceiveMessage(IOSMsgQueueId msgQueueId, IOSMessage* messageOut, uint32 flags)\n\t\t{\n",
     "\t\tIOS_ERROR IOS_ReceiveMessage(IOSMsgQueueId msgQueueId, IOSMessage* messageOut, uint32 flags)\n\t\t{\n"
     "\t\t\t// emucap: a service thread is idle from here until it takes the next message.\n"
     "\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_ios_receive_enter();\n")
edit(K,
     "\t\t\tmsgQueue->numQueuedMessages -= 1;\n\t\t\tmsgQueue->cv_send.notify_one();\n\t\t\treturn IOS_ERROR_OK;\n",
     "\t\t\tmsgQueue->numQueuedMessages -= 1;\n"
     "\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_ios_receive_got();\n"
     "\t\t\tmsgQueue->cv_send.notify_one();\n\t\t\treturn IOS_ERROR_OK;\n")
# Timers: emulated microseconds in deterministic mode, fired from the CPU's scheduler pass.
edit(K,
     "\t\t\tHRTick nextFire = HighResolutionTimer::now().getTick() + HighResolutionTimer::microsecondsToTicks(startMicroseconds);\n"
     "\t\t\ttimer.repeat = HighResolutionTimer::microsecondsToTicks(repeatMicroseconds);\n",
     "\t\t\tHRTick nextFire = HighResolutionTimer::now().getTick() + HighResolutionTimer::microsecondsToTicks(startMicroseconds);\n"
     "\t\t\ttimer.repeat = HighResolutionTimer::microsecondsToTicks(repeatMicroseconds);\n"
     "\t\t\tif (emucap_det_enabled())\n\t\t\t{\n"
     "\t\t\t\t// emucap: emulated microseconds; IOS_EmucapFireDueTimers fires them.\n"
     "\t\t\t\tnextFire = emucap_det_micros() + startMicroseconds + 1;\n"
     "\t\t\t\ttimer.repeat = repeatMicroseconds;\n\t\t\t}\n")
edit(K,
     "\t\t\twhile (!sTimerThreadStop)\n\t\t\t{\n\t\t\t\tif (sTimerByFireTime.empty())\n",
     "\t\t\twhile (!sTimerThreadStop)\n\t\t\t{\n"
     "\t\t\t\tif (emucap_det_enabled())\n\t\t\t\t{\n"
     "\t\t\t\t\t// emucap: timers fire from emulated time on the CPU thread.\n"
     "\t\t\t\t\tsTimerCV.wait(_l);\n\t\t\t\t\tcontinue;\n\t\t\t\t}\n"
     "\t\t\t\tif (sTimerByFireTime.empty())\n")
edit(K,
     "\t\t/* devices and IPC */\n",
     "\t\t// emucap: fire every IOSU timer that is due in emulated time (deterministic mode).\n"
     "\t\tvoid IOS_EmucapFireDueTimers()\n\t\t{\n"
     "\t\t\tstd::unique_lock _l(sTimerMutex);\n"
     "\t\t\tconst HRTick now = emucap_det_micros();\n"
     "\t\t\twhile (!sTimerByFireTime.empty())\n\t\t\t{\n"
     "\t\t\t\tIOSTimerId timerId = *sTimerByFireTime.begin();\n"
     "\t\t\t\tIOSTimer& timer = sTimers[timerId];\n"
     "\t\t\t\tif (now < timer.nextFire)\n\t\t\t\t\tbreak;\n"
     "\t\t\t\tif (timer.repeat == 0)\n\t\t\t\t\tIOS_TimerSetNextFireTime(timer, 0);\n"
     "\t\t\t\telse\n\t\t\t\t\tIOS_TimerSetNextFireTime(timer, timer.nextFire + timer.repeat);\n"
     "\t\t\t\tIOSMsgQueueId queueId = timer.queueId;\n"
     "\t\t\t\tuint32 message = timer.message;\n"
     "\t\t\t\t_l.unlock();\n"
     "\t\t\t\tIOS_SendMessage(queueId, message, 1);\n"
     "\t\t\t\t_l.lock();\n\t\t\t}\n\t\t}\n\n"
     "\t\t/* devices and IPC */\n")

L = "src/Cafe/IOSU/legacy/iosu_ioctl.cpp"
include_after(L, '#include "util/helpers/Semaphore.h"\n')
edit(L,
     "\tioQueueEntry->ppcThread = coreinit::OSGetCurrentThread();\n",
     "\tioQueueEntry->ppcThread = coreinit::OSGetCurrentThread();\n"
     "\tif (emucap_det_enabled())\n\t\temucap_det_legacy_ioctl(1);\n")
edit(L,
     "\tioQueueEntry->isCompleted = true;\n\tcoreinit::OSResumeThread(ioQueueEntry->ppcThread);\n",
     "\tioQueueEntry->isCompleted = true;\n\tcoreinit::OSResumeThread(ioQueueEntry->ppcThread);\n"
     "\tif (emucap_det_enabled())\n\t\temucap_det_legacy_ioctl(-1);\n")

# ---- Fixed account identity -------------------------------------------------------------------
A = "src/Cafe/Account/Account.cpp"
include_after(A, '#include "Common/FileStream.h"\n')
edit(A,
     "\tstatic std::mt19937 s_mte(s_random_device());\n",
     "\tstatic std::mt19937 s_mte(emucap_det_enabled() ? 0x454d5543u : s_random_device());\n")

# ---- build ------------------------------------------------------------------------------------
edit("src/Cafe/CMakeLists.txt",
     "  emucap/emucap_cemu.cpp\n",
     "  emucap/emucap_cemu.cpp\n  emucap/emucap_cemu_det.cpp\n")
print("det ok")
