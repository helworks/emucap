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
edit("src/config/ActiveSettings.cpp",
     "bool ActiveSettings::IsOnlineEnabled()\n{\n",
     "bool ActiveSettings::IsOnlineEnabled()\n{\n"
     "\tif (emucap_det_enabled())\n\t\treturn false; // external network events have no replay model\n")

# Offline policy is enforced at the actual event/network boundaries as well as
# configuration: titles may call DNS, sockets or curl without asking nn_ac first.
F = "src/Cafe/IOSU/legacy/iosu_fpd.cpp"
include_after(F, '#include "Common/CafeString.h"\n')
for signature in (
    "\t\tvoid NotificationHandler(NexFriends::NOTIFICATION_TYPE type, uint32 pid)\n\t\t{\n",
    "\t\t\tvoid RemoveExpired()\n\t\t\t{\n",
    "\t\t\tvoid TimerUpdate() override\n\t\t\t{\n",
    "\t\t\tvoid StartFriendSession()\n\t\t\t{\n",
):
    edit(F, signature, signature + "\t\t\t\tif (emucap_det_enabled())\n\t\t\t\t\treturn;\n")

# NIM and BOSS contain direct host-network paths independent of IsOnlineEnabled.
B = "src/Cafe/IOSU/legacy/iosu_boss.cpp"
include_after(B, '#include "config/ActiveSettings.h"\n')
for signature in (
    "\tuint32 task_run(const char* taskId, uint32 accountId, uint64 titleId)\n\t{\n",
    "\tbool task_wait(const char* taskId, uint32 accountId, uint64 titleId, uint32 wait_state, uint32 timeout = 0)\n\t{\n",
):
    edit(B, signature, signature + '\t\tif (emucap_det_enabled())\n\t\t\temucap_det_unsupported("BOSS network task/wait");\n')
NI = "src/Cafe/IOSU/legacy/iosu_nim.cpp"
include_after(NI, '#include "iosu_nim.h"\n')
edit(NI, "\t\tbool nim_CheckDownloadsDisabled()\n\t\t{\n",
     "\t\tbool nim_CheckDownloadsDisabled()\n\t\t{\n\t\t\tif (emucap_det_enabled())\n\t\t\t\treturn true;\n")
edit(NI, "\t\tvoid iosuNim_waitUntilPackageListReady()\n\t\t{\n",
     "\t\tvoid iosuNim_waitUntilPackageListReady()\n\t\t{\n"
     "\t\t\tif (emucap_det_enabled())\n\t\t\t{\n\t\t\t\tg_nim.packageListReady = true;\n\t\t\t\treturn;\n\t\t\t}\n")
edit(NI, "\t\tsint32 nim_getIconDatabaseEntry(uint64 titleId, void* idbeIconOutput)\n\t\t{\n",
     "\t\tsint32 nim_getIconDatabaseEntry(uint64 titleId, void* idbeIconOutput)\n\t\t{\n"
     '\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_unsupported("NIM external icon database");\n')
ACT = "src/Cafe/IOSU/legacy/iosu_act.cpp"
include_after(ACT, '#include "config/ActiveSettings.h"\n')
for signature in (
    "uint32 iosuAct_acquirePrincipalIdByAccountId(const char* nnid, uint32* pid)\n{\n",
    "\t\tnnResult AcquireNexToken(uint8 accountSlot, uint64 titleId, uint16 titleVersion, uint32 serverId, uint8* tokenOut, uint32 tokenLen)\n\t\t{\n",
    "\t\tnnResult AcquireIndependentServiceToken(uint8 accountSlot, uint64 titleId, uint16 titleVersion, std::string_view clientId, uint8* tokenOut, uint32 tokenLen)\n\t\t{\n",
):
    edit(ACT, signature, signature + '\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_unsupported("ACT network lookup/token");\n')

S = "src/Cafe/OS/libs/nsysnet/nsysnet.cpp"
include_after(S, '#include "Common/socket.h"\n')
for name in ("socket", "accept", "connect", "select", "gethostbyname", "gethostbyaddr", "getaddrinfo",
             "send", "recv", "recvfrom", "recvfrom_ex", "sendto", "sendto_multi", "sendto_multi_ex"):
    signature = f"void nsysnetExport_{name}(PPCInterpreter_t* hCPU)\n{{\n"
    edit(S, signature, signature + f'\tif (emucap_det_enabled())\n\t\temucap_det_unsupported("nsysnet.{name}");\n')

C = "src/Cafe/OS/libs/nlibcurl/nlibcurl.cpp"
include_after(C, '#include "config/ActiveSettings.h"\n')
edit(C, "CURL_t* curl_easy_init()\n{\n",
     "CURL_t* curl_easy_init()\n{\n"
     '\tif (emucap_det_enabled())\n\t\temucap_det_unsupported("nlibcurl request creation");\n')

AC = "src/Cafe/OS/libs/nn_ac/nn_ac.cpp"
include_after(AC, '#include "nn_ac.h"\n')
edit(AC, "\t*isConnectedOut = 1;\n", "\t*isConnectedOut = emucap_det_enabled() ? 0 : 1;\n")
edit(AC, "\t\t\t*connected = TRUE;\n", "\t\t\t*connected = emucap_det_enabled() ? FALSE : TRUE;\n")
edit(AC, "\t\t\t*status = AC_STATUS::OK;\n", "\t\t\t*status = emucap_det_enabled() ? AC_STATUS::FAILED : AC_STATUS::OK;\n")
for signature in ("\tnnResult ConnectAsync()\n\t{\n", "\tuint32 Connect()\n\t{\n"):
    edit(AC, signature, signature + '\t\tif (emucap_det_enabled())\n\t\t\temucap_det_unsupported("nn_ac.Connect");\n')

# Managed VPAD reads consume only the recorded buttons and neutral sensor data,
# independent of host focus, hotplug, touch, axes, motion and controller polling.
V = "src/Cafe/OS/libs/vpad/vpad.cpp"
include_after(V, '#include "Cafe/emucap/emucap_cemu.h"\n')
edit(V,
     "\t\tconst auto controller = InputManager::instance().get_vpad_controller(channel);\n",
     "\t\tif (emucap_det_enabled() && g_emucap_vpad_active.load())\n\t\t{\n"
     "\t\t\tif (channel != 0)\n\t\t\t{\n"
     "\t\t\t\tif (error) *error = VPAD_READ_ERR_NO_CONTROLLER;\n"
     "\t\t\t\tif (length > 0) status->vpadErr = -1;\n\t\t\t\treturn 0;\n\t\t\t}\n"
     "\t\t\tstatic uint32 previous = 0;\n"
     "\t\t\tconst uint32 hold = g_emucap_vpad_hold.load();\n"
     "\t\t\tstatus->hold = hold;\n\t\t\tstatus->trig = hold & ~previous;\n"
     "\t\t\tstatus->release = previous & ~hold;\n\t\t\tprevious = hold;\n"
     "\t\t\tstatus->slideVolume = status->slideVolume2 = 0xff;\n"
     "\t\t\tif (error) *error = VPAD_READ_ERR_NONE;\n\t\t\treturn 1;\n\t\t}\n"
     "\t\tconst auto controller = InputManager::instance().get_vpad_controller(channel);\n")
for name in ("VPADControlMotor", "VPADStopMotor"):
    signature = f"void vpadExport_{name}(PPCInterpreter_t* hCPU)\n{{\n"
    edit(V, signature, signature + "\tif (emucap_det_enabled())\n\t{\n"
         "\t\tosLib_returnFromFunction(hCPU, 0);\n\t\treturn;\n\t}\n")
edit(V,
     "\t\t\tif(const auto controller = instance.get_vpad_controller(i))\n",
     "\t\t\tif ((emucap_det_enabled() && g_emucap_vpad_active.load()) ? i == 0 : bool(instance.get_vpad_controller(i)))\n")
I = "src/input/InputManager.cpp"
include_after(I, '#include "config/ActiveSettings.h"\n')
edit(I,
     "std::shared_ptr<WPADController> InputManager::get_wpad_controller(size_t index) const\n{\n",
     "std::shared_ptr<WPADController> InputManager::get_wpad_controller(size_t index) const\n{\n"
     "\tif (emucap_det_enabled())\n\t\treturn {}; // unrecorded external controllers are unavailable\n")
M = "src/Cafe/OS/libs/mic/mic.cpp"
include_after(M, '#include "config/CemuConfig.h"\n')
edit(M, "bool mic_isConnected(uint32 drcIndex)\n{\n",
     "bool mic_isConnected(uint32 drcIndex)\n{\n\tif (emucap_det_enabled())\n\t\treturn false;\n")
edit(M, "void mic_feedSamples(uint32 drcIndex, sint16* sampleData, sint32 numSamples)\n{\n",
     "void mic_feedSamples(uint32 drcIndex, sint16* sampleData, sint32 numSamples)\n{\n"
     "\tif (emucap_det_enabled())\n\t\treturn; // no unrecorded host microphone samples\n")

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
edit("src/Cafe/OS/libs/coreinit/coreinit_Thread.cpp",
     "\t\t__OSThreadStoreContext(hCPU, thread);\n",
     "\t\t__OSThreadStoreContext(hCPU, thread);\n"
     "\t\tif (emucap_det_enabled())\n"
     "\t\t\temucap_cemu_note_thread(memory_getVirtualOffsetFromPointer(thread));\n")

# ---- GPU lockstep -----------------------------------------------------------------------------
include_after("src/Cafe/HW/Latte/Core/LatteTiming.cpp", '#include "Cafe/CafeSystem.h"\n')
# A display driver may enable host-driven vsync independently of the wrapper's
# settings. Never let its callback publish flips/events outside a guest GPU turn.
edit("src/Cafe/HW/Latte/Core/LatteTiming.cpp",
     "void LatteTiming_EnableHostDrivenVSync()\n{\n",
     "void LatteTiming_EnableHostDrivenVSync()\n{\n"
     "\tif (emucap_det_enabled())\n\t\treturn;\n")
edit("src/Cafe/HW/Latte/Core/LatteTiming.cpp",
     "void LatteTiming_NotifyHostVSync()\n{\n",
     "void LatteTiming_NotifyHostVSync()\n{\n"
     "\tif (emucap_det_enabled())\n\t\treturn;\n")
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

# NFC removal is guest-visible (signals deactivateEvent). Its 1500 ms lifetime
# must advance with guest time, including when the producer keeps the CPU frozen.
N = "src/Cafe/OS/libs/nn_nfp/nn_nfp.cpp"
include_after(N, '#include "Cafe/CafeSystem.h"\n')
edit(N,
     "bool nnNfp_touchNfcTagFromFile(const fs::path& filePath, uint32* nfcError)\n{\n",
     "bool nnNfp_touchNfcTagFromFile(const fs::path& filePath, uint32* nfcError)\n{\n"
     '\tif (emucap_det_enabled())\n\t\temucap_det_unsupported("unrecorded NFC file insertion");\n')
edit(N,
     "\tnfp_data.amiiboTouchTime = GetTickCount();\n",
     "\tnfp_data.amiiboTouchTime = emucap_det_enabled() ? uint32(emucap_det_micros() / 1000) : GetTickCount();\n")
edit(N,
     "\tuint32 amiiboElapsedTouchTime = GetTickCount() - nfp_data.amiiboTouchTime;\n",
     "\tconst uint32 now = emucap_det_enabled() ? uint32(emucap_det_micros() / 1000) : GetTickCount();\n"
     "\tuint32 amiiboElapsedTouchTime = now - nfp_data.amiiboTouchTime;\n")

# ---- IOSU: quiescence accounting and emulated-time timers -------------------------------------
K = "src/Cafe/IOSU/kernel/iosu_kernel.cpp"
include_after(K, '#include "util/highresolutiontimer/HighResolutionTimer.h"\n')
edit(K, INC, INC + '#include <deque>\n')
edit(K,
     "\t\t\tstd::condition_variable cv_recv;\n",
     "\t\t\tstd::condition_variable cv_recv;\n"
     "\t\t\tstd::deque<uint64> emucapTickets;\n"
     "\t\t\tstd::thread::id emucapReceiver;\n")
edit(K,
     "\t\t\tmsgQueue->numQueuedMessages += 1;\n\t\t\tmsgQueue->cv_recv.notify_one();\n\t\t\treturn IOS_ERROR_OK;\n",
     "\t\t\tmsgQueue->numQueuedMessages += 1;\n"
     "\t\t\tif (emucap_det_enabled())\n\t\t\t\tmsgQueue->emucapTickets.push_back(emucap_det_ios_message_sent());\n"
     "\t\t\tmsgQueue->cv_recv.notify_one();\n\t\t\treturn IOS_ERROR_OK;\n")
edit(K,
     "\t\t\t\tif (msgQueue->numQueuedMessages == msgQueue->msgArraySize)\n\t\t\t\t{\n",
     "\t\t\t\tif (msgQueue->numQueuedMessages == msgQueue->msgArraySize)\n\t\t\t\t{\n"
     "\t\t\t\t\tif (emucap_det_enabled() && !dontBlock)\n"
     "\t\t\t\t\t\temucap_det_unsupported(\"full blocking IOSU send\");\n")
edit(K,
     "\t\t\t\tmsgQueue->cv_recv.wait(_l);\n",
     "\t\t\t\t// emucap: idle only at an actual blocking receive. Polls, invalid\n"
     "\t\t\t\t// handles and immediately available messages keep the service active.\n"
     "\t\t\t\tif (emucap_det_enabled())\n\t\t\t\t\temucap_det_ios_receive_enter();\n"
     "\t\t\t\tmsgQueue->cv_recv.wait(_l);\n")
edit(K,
     "\t\t\twhile (true)\n\t\t\t{\n\t\t\t\tif (msgQueue->numQueuedMessages == 0)\n",
     "\t\t\tif (emucap_det_enabled())\n\t\t\t{\n"
     "\t\t\t\tconst auto receiver = std::this_thread::get_id();\n"
     "\t\t\t\tif (msgQueue->emucapReceiver != std::thread::id{} && msgQueue->emucapReceiver != receiver)\n"
     "\t\t\t\t\temucap_det_unsupported(\"multiple consumers of an IOSU service queue\");\n"
     "\t\t\t\tmsgQueue->emucapReceiver = receiver;\n\t\t\t}\n"
     "\t\t\twhile (true)\n\t\t\t{\n\t\t\t\tif (msgQueue->numQueuedMessages == 0)\n")
edit(K,
     "\t\t\t*messageOut = msgQueue->msgArray[(uint32)msgQueue->readIndex];\n",
     "\t\t\tif (emucap_det_enabled())\n\t\t\t{\n"
     "\t\t\t\tif (msgQueue->emucapTickets.empty())\n"
     "\t\t\t\t\temucap_det_unsupported(\"IOSU message lacks logical dispatch ticket\");\n"
     "\t\t\t\tconst uint64 ticket = msgQueue->emucapTickets.front();\n"
     "\t\t\t\t_l.unlock(); // never hold the IOS global mutex while waiting for another service\n"
     "\t\t\t\temucap_det_ios_receive_enter();\n"
     "\t\t\t\temucap_det_ios_receive_got(ticket);\n"
     "\t\t\t\t_l.lock();\n"
     "\t\t\t\tif (msgQueue->queueHandle != msgQueueId || msgQueue->emucapTickets.empty() || msgQueue->emucapTickets.front() != ticket)\n"
     "\t\t\t\t\temucap_det_unsupported(\"IOSU queue changed while acquiring dispatch ownership\");\n"
     "\t\t\t\tmsgQueue->emucapTickets.pop_front();\n\t\t\t}\n"
     "\t\t\t*messageOut = msgQueue->msgArray[(uint32)msgQueue->readIndex];\n")
edit(K,
     "\t\t\tmsgQueue.queueHandle = queueHandle;\n",
     "\t\t\tmsgQueue.queueHandle = queueHandle;\n"
     "\t\t\tmsgQueue.emucapTickets.clear();\n"
     "\t\t\tmsgQueue.emucapReceiver = {};\n")
edit(K,
     "\t\t\tmsgQueue->msgArraySize = 0;\n",
     "\t\t\tif (emucap_det_enabled() && !msgQueue->emucapTickets.empty())\n"
     "\t\t\t\temucap_det_unsupported(\"destroying an IOSU queue with pending logical work\");\n"
     "\t\t\tmsgQueue->msgArraySize = 0;\n")
for signature in (
    "\t\tIOS_ERROR IOS_ResourceReply(IPCCommandBody* cmd, IOS_ERROR result)\n\t\t{\n",
    "\t\tvoid _IPCReplyAndRelease(IOSDispatchableCommand* dispatchCmd, uint32 result)\n\t\t{\n",
):
    edit(K, signature, signature + "\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_ios_require_owner();\n")
NN = "src/Cafe/IOSU/nn/iosu_nn_service.cpp"
include_after(NN, '#include "util/helpers/helpers.h"\n')
edit(NN,
     "\t\tIPCCommandBody* IPCSimpleService::ServiceCallDelayCurrentResponse()\n\t\t{\n",
     "\t\tIPCCommandBody* IPCSimpleService::ServiceCallDelayCurrentResponse()\n\t\t{\n"
     '\t\t\tif (emucap_det_enabled())\n\t\t\t\temucap_det_unsupported("delayed external IOSU reply");\n')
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
edit("src/Cafe/IOSU/legacy/iosu_ioctl.h",
     "\tOSThread_t* ppcThread;\n",
     "\tOSThread_t* ppcThread;\n\tuint64 emucapTicket = 0; // host-only logical dispatch identity\n")
edit(L,
     "\tioQueueEntry->ppcThread = coreinit::OSGetCurrentThread();\n",
     "\tioQueueEntry->ppcThread = coreinit::OSGetCurrentThread();\n"
     "\tif (emucap_det_enabled())\n\t\tioQueueEntry->emucapTicket = emucap_det_ios_message_sent();\n")
edit(L,
     "\treturn _ioctlRingbuffer[deviceIndex].Pop();\n",
     "\tauto* entry = _ioctlRingbuffer[deviceIndex].Pop();\n"
     "\tif (emucap_det_enabled())\n\t\temucap_det_ios_receive_got(entry->emucapTicket);\n"
     "\treturn entry;\n", count=2)
edit(L,
     "ioQueueEntry_t* iosuIoctl_getNextWithTimeout(uint32 deviceIndex, sint32 ms)\n{\n",
     "ioQueueEntry_t* iosuIoctl_getNextWithTimeout(uint32 deviceIndex, sint32 ms)\n{\n"
     '\tif (emucap_det_enabled())\n\t\temucap_det_unsupported("legacy timed IOSU receive");\n')
edit(L,
     "\tioQueueEntry->isCompleted = true;\n\tcoreinit::OSResumeThread(ioQueueEntry->ppcThread);\n",
     "\tioQueueEntry->isCompleted = true;\n\tcoreinit::OSResumeThread(ioQueueEntry->ppcThread);\n"
     "\tif (emucap_det_enabled())\n\t\temucap_det_ios_receive_enter();\n")
edit(L,
     "void iosuIoctl_completeRequest(ioQueueEntry_t* ioQueueEntry, uint32 returnValue)\n{\n",
     "void iosuIoctl_completeRequest(ioQueueEntry_t* ioQueueEntry, uint32 returnValue)\n{\n"
     "\tif (emucap_det_enabled())\n\t\temucap_det_ios_require_owner();\n")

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
