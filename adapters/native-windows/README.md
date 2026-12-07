# native-windows pause driver

Pause/resume for the native Windows helengine player (`helengine_windows.exe`, Win32 + Direct3D 11) through the
Win32 debug API. No engine source is changed and no debugger package is needed (pure Python 3.11 ctypes; numpy only
for the qualification harness).

Files:
- `hwpause_win.py` - the driver (`NativeWindowsPauser`) and a `serve`/client CLI.
- `pdb_fields.py` - reads `Win32Application` field offsets from the player's PDB with the system dbghelp.dll.
- `prove_windows.py` - qualification against the Demo Disc build; writes `receipt.json`.

## Mechanism and why

`DebugActiveProcess(pid)` then immediately `DebugSetProcessKillOnExit(FALSE)` (a detach, or the driver dying, never
kills the player - tested by killing the serving driver while the player was paused). `pause` =
`DebugBreakProcess` and then HOLD the resulting `EXCEPTION_BREAKPOINT` debug event (exception address =
`ntdll!DbgBreakPoint`) without calling `ContinueDebugEvent`. While a debug event is outstanding the kernel keeps
every thread of the debuggee frozen, including threads created afterwards, so receiving that event is a real
acknowledgment that all threads are stopped - unlike `SuspendThread`/`NtSuspendProcess`, which are asynchronous,
need per-thread suspend-count bookkeeping, and race with thread creation. `resume` = `ContinueDebugEvent(DBG_CONTINUE)`.
Debug events that arrive while running (thread/DLL events, the player's own first-chance C++ exceptions) are passed
straight back (`DBG_EXCEPTION_NOT_HANDLED` for exceptions), so behaviour is unchanged while running.

Only the thread that attached receives debug events, so all calls happen on one thread. Use the class in-process,
or `python hwpause_win.py serve <pid> [port]` (owns the debug loop) plus
`python hwpause_win.py pause|resume|status|regs [tid]|read <addr> <size>|digest [--regions]|detach [--port N]`.

- `pause()` already paused -> `ok: true, changed: false`. `resume()` while running -> `ok: false, error: not paused`.
- No stop event within the host liveness guard (30 s) -> `DriverError`, never success.
- `registers()` - `GetThreadContext(CONTEXT_ALL)` of every thread: GPRs, RIP, flags, XMM/x87 save area,
  sha256 of the whole context, kernel/user CPU time. `thread_cycles()` - `QueryThreadCycleTime` (note:
  `GetThreadContext` itself charges ~20k cycles to the target thread, so cycle comparisons are taken around it).
- `read_memory(addr, size)`, `digest_private_writable()` - SHA-256 over EVERY byte of committed, private,
  writable (RW/WC/ERW/EWC, non-guard) memory, plus per-region digests.

## Frame counter (observation only)

The available Demo Disc build predates the debug REST, so the frame counter is read from memory:
`Win32Application::RenderedFrameCount/IdleFrameCount/ActiveFrameCount` (offsets from the PDB) on `main`'s stack,
located by the identity Rendered == Idle + Active plus growth between two pauses. The player only counts frames when
launched with `--frames N`, so the qualification passes `--frames 2000000000`.

## What is and is not frozen

Frozen and proven: every user-mode thread of the player (64-65 threads; 55 are NVIDIA UMD threads): identical
contexts, unchanged CPU times, zero cycles between observations, frame counter unchanged.

Not frozen (the debug API cannot reach it): kernel-mode and device activity on the process's behalf - the GPU
finishing submitted work, the WDDM/NVIDIA kernel driver, the kernel thread-pool worker factory. Observed effects in
committed private memory while every thread was frozen: commit/decommit of large private regions (~10.7 MB and
~1.9 MB, about 12 s after launch, in 2 of 6 pauses during qualification), and in earlier probes a 0x44000-byte
private region with a counter written ~600 times/s and a new thread stack being created. A control process (Python
sleep loop) paused the same way showed zero memory change. See `receipt.json`.
