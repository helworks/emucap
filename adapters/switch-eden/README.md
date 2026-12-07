# switch-eden pause driver (Eden GDB stub)

Pause/resume for the Switch Demo Disc NRO in Eden v0.2.0-rc2 through Eden's built-in GDB stub
(`eden-cli.exe -d <port>`), driven by a stdlib Python GDB RSP client. No engine changes.

- Launch: `eden_launch.py` starts a PORTABLE copy of Eden (`eden-cli.exe` + `user\` folder next
  to it, keys copied from the emus folder) minimized without focus, so `%APPDATA%\eden` is
  untouched. Eden suspends every guest thread when the debugger attaches.
- `pause`: RSP `^C` -> stop reply. `pause` while paused re-queries `?` -> `already_paused`.
- `resume`: `c`. `resume` while running is rejected (`not-paused`) without sending anything.
- observation: per-thread registers (`qfThreadInfo` + `Hg`/`g`), `monitor get mappings`, and a
  sha256 of every `rw` mapping read in full with `m` (plus readable non-code data as info).
- `prove_eden.py <nro> <out_dir> [--cycles boot:0.15,early:1.0,steady:6]` runs the
  qualification and writes `receipt.json`.

How Eden implements it (src/core/debugger/debugger.cpp): interrupt -> `PauseEmulation()` calls
`RequestSuspend(SuspendType::Debug)` on every thread of the debugged process and immediately
sends the stop reply. Core timing, the GPU, audio (ADSP) and HLE services are NOT paused; only
guest threads are debug-suspended. `RequestSuspend` is a request: a thread executing in the JIT
is only parked at its next kernel entry, so the stop reply can arrive BEFORE the thread is
actually off-core, and `g` returns the thread's last saved context (stale) in that window.

Observed (receipt.json): on the Demo Disc NRO, a pause issued 0.15 s after the first resume was
acknowledged with the entry-point PC, yet the guest kept executing up to its first SVC
(`svc #1` SetHeapSize; a 3.4 GB heap appeared and the PC moved) after the acknowledgement. That
is a false success under the emucap contract. Reading a 3.4 GB heap through `m` takes ~175 s per
observation (~20 MB/s).
