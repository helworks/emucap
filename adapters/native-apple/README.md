# native-apple: whole-process pause design (NOT RUN)

Status: **NOT RUN. Design only.** The Mac (`distro@192.168.15.7`) was unreachable over SSH (connection
timed out) on 2026-12-07, both at the start and at the end of the work. Nothing below has been executed
or verified on macOS. Treat it as a plan.

## Mechanism: LLDB Python API (SBProcess) in synchronous mode

- Launch the player under lldb rather than attaching. Attaching to an unrelated process requires the
  `com.apple.security.get-task-allow` entitlement on the target, or SIP/developer-mode privileges.
  A locally signed debug build normally carries get-task-allow. **This must be verified** with
  `codesign -d --entitlements - <app>`.
- Run `xcrun lldb` with its bundled Python (`lldb -P` gives the module path). Then:
  `debugger = lldb.SBDebugger.Create(); debugger.SetAsync(False)` with
  `target = debugger.CreateTarget(exe)`, `launch_info.SetArguments(...)`,
  `launch_info.SetEnvironmentEntries(...)` and `process = target.Launch(launch_info, error)`.
  Then `process.Continue()` with async enabled, so the driver keeps control.
- pause: `process.Stop()`. On Darwin this calls `task_suspend` on the Mach task, which suspends every
  thread, including threads created later, because suspension is task-wide. Then wait for
  `eStateStopped` on the listener.
- Acknowledgement must be verified independently of lldb, as on Linux:
  `task_threads()` → `thread_info(THREAD_BASIC_INFO)` for each thread. Each thread must have
  `suspend_count > 0` or `run_state != TH_STATE_RUNNING`, and `user_time`/`system_time` must stay
  constant across observations. Also compare the thread counts from `process.GetNumThreads()` and
  `task_threads`. Reaching `task_threads` from Python needs `ctypes` against `libsystem_kernel`. That
  works only from the debugger process, which holds the task port.
- Registers: `thread.GetFrameAtIndex(0).GetRegisters()` for each thread (arm64: x0-x28, fp, lr, sp,
  pc, cpsr; also SIMD).
- Memory digest: `SBProcess.GetMemoryRegions()`. Keep the regions that are writable and not shared
  (`SBMemoryRegionInfo.IsWritable()`; check the share mode with `vmmap`/`mach_vm_region` extended info).
  Read them in full with `process.ReadMemory`, which is slow for GBs: use 16 MiB chunks, or
  `mach_vm_read_overwrite` directly.
- resume: `process.Continue()`, then wait for `eStateRunning`. Calling it while running returns
  `not_paused`.
- detach: `process.Detach()` while stopped. Then confirm the process keeps running: the frame counter
  advances and `sysctl kern.proc` P_TRACED is cleared.

## Outside the frozen set on macOS

WindowServer, the Metal/AGX GPU and its kernel extension (in-flight command buffers complete),
coreaudiod, and any XPC services the player talks to (MTLCompilerService, which compiles shaders out
of process). These keep running. If the player blocks on one of them it simply waits, and the waiting
causes no progress of its own.

## Things that must be verified on the Mac before claiming anything

1. Find an Apple Demo Disc build (or build it with the repo's documented script into its standard
   output location) and record its sha256.
2. Check that lldb may launch it (entitlements, Developer Mode, `DevToolsSecurity -status`).
3. Find a headless or offscreen run mode for the Apple host. If there is none, it needs a logged-in GUI
   session. Do not disturb Helena's session.
4. Find the progress counter. Check whether the Apple host has a frame-timing print like
   `HELENGINE_LINUX_FRAME_TIMINGS`. If not, locate a frame counter through lldb symbols.
5. The same checks as Linux: 5+ observations per pause and 3 phases; pause-when-paused and
   resume-when-running behave correctly; detach leaves the process running.
