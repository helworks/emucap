# native-linux: whole-process pause for native Linux HelEngine players

`native_pause.py` freezes a running native `helengine_linux` player from the outside, using gdb.
The engine has no pause command, and this driver does not add one: helengine sources are not touched.

## Mechanism: GDB/MI all-stop (not raw ptrace, not SIGSTOP)

- gdb runs with `mi-async on`, `non-stop off`. It **launches** the player as its own child. Yama
  `ptrace_scope=1` lets only an ancestor attach, so `gdb -p` on an unrelated process is refused.
  The driver is gdb's parent, so it may also read `/proc/<pid>/mem`.
- gdb traces every LWP through `PTRACE_O_TRACECLONE`, so threads created after launch (Vulkan/NVIDIA
  driver threads, SDL threads) are automatically inside the frozen set. All-stop `-exec-interrupt`
  stops every thread before the `*stopped` record is emitted.
- Why gdb/MI over hand-written ptrace: gdb already deals with clone races, group-stop vs ptrace-stop,
  signal re-injection, exec of the startup shell, and register sets (including AVX). It also gives the
  same transport style as emucap's GDB bridges (xemu, DeSmuME). Why not SIGSTOP: it can't be
  acknowledged per thread, and it cannot read registers without a tracer anyway.
- Signals other than SIGINT are passed through without stopping (`handle all nostop noprint pass`).
  gdb swallows the SIGINT it uses for the interrupt (`nopass`).

## Acknowledgement contract

`pause` returns `ok` only when all three of these hold:
1. gdb emitted `*stopped` (reason `signal-received`/SIGINT, `stopped-threads="all"`),
2. `-thread-info` reports every thread `state="stopped"`,
3. every `/proc/<pid>/task/<tid>/stat` is in state `t` (ptrace stop), and the `/proc` tid set equals
   gdb's LWP set.

If any of these fails, `pause` returns `{"ok":false,"error":{"kind":"not_frozen",...}}`. The only
time limit is a host liveness guard (60 s per gdb reply). When it fires, the call returns an explicit
`liveness_guard`/`pause_unacknowledged` error and is never reported as success.

- `pause` while already frozen: re-runs the verification and returns `ok`, `changed:false`.
- `resume` while running: returns the error `not_paused`, the same convention emucap uses for Mesen.
- `resume`: `-exec-continue`, then waits for the `*running` acknowledgement.
- `detach`: pauses if needed, then `-target-detach`. The process continues untraced (`TracerPid: 0`).
- `terminate`: SIGKILL to the launched game PID only, then gdb exits.

## What is and is not frozen

Frozen: every thread of the player process. That includes the threads that libvulkan/NVIDIA userspace
creates inside the process.

Not frozen (outside the process):
- the X server (private Xvfb)
- the NVIDIA kernel driver and the GPU itself. Command buffers already submitted can finish, and the
  GPU can DMA into **shared** device mappings (`/dev/nvidia*`, `rw-s`, not part of the digest).
- audio/PulseAudio/PipeWire servers, if the player opened a stream
- nvidia-persistenced
- the kernel (timers keep running, so wall-clock-based frame deltas jump after resume)

The player's own frame loop uses `steady_clock` deltas, so the first frame after resume sees a large
`elapsed`. That is the game's own behaviour and is not changed here.

## Usage

```sh
DISPLAY=:N python3 native_pause.py serve --socket /tmp/x/sock --log /tmp/x/game.log --cwd /tmp/x \
  --env LD_LIBRARY_PATH=<package>/lib:/home/helena/dev/helworks/tools/linux-native/usr/lib/x86_64-linux-gnu \
  --env VK_DRIVER_FILES=/usr/share/vulkan/icd.d/nvidia_icd.json --env HELENGINE_LINUX_FRAME_TIMINGS=1 \
  --env DISPLAY=:N -- <package>/helengine_linux --content <package>
python3 native_pause.py call --socket /tmp/x/sock pause
python3 native_pause.py call --socket /tmp/x/sock read_registers '{"thread":"1"}'
python3 native_pause.py call --socket /tmp/x/sock read_memory '{"address":"0x5555...","length":64}'
python3 native_pause.py call --socket /tmp/x/sock observe        # all-thread regs, /proc times, memory digest
python3 native_pause.py call --socket /tmp/x/sock resume
python3 native_pause.py call --socket /tmp/x/sock detach | terminate
```

`observe` hashes every writable private mapping (`rw?p`) in full through `/proc/<pid>/mem`. Pages
that the kernel refuses to read are counted in `unread_bytes`; on this host those are the
`MADV_GUARD_INSTALL` thread-stack guard pages (`VmFlags: gu`). Everything else is hashed.

Progress counter: setting `HELENGINE_LINUX_FRAME_TIMINGS=1` (an existing player switch) makes the
player print `frame_ms frame=N` with `std::endl` once per frame, and the driver redirects that output
to `--log`.

## Qualification

`qualify_pause.py` launches a private Xvfb (`-displayfd`), runs the driver, and runs pause cycles at
the boot/loading phase, early in-scene and late in-scene. Each pause gets 5+ full observations spread
over host time, plus the idempotency checks, a resume-progress check and a detach check. It writes a
receipt JSON.

Status (2026-12-07):
- **38/38 on a stand-in player.** The stand-in is the `heldota` `helengine_linux` package: the same
  helengine-linux SDL3/Vulkan host with generated Core, run windowed on a private Xvfb with the
  GTX 1070. The receipt is `/tmp/helworks-pause-20261207/linux/receipt.json`.
- **Not yet run on the Demo Disc.** No Linux Demo Disc package exists. Building one was blocked
  because the helengine checkout has uncommitted changes in `engine/helengine.vulkan/native`, and the
  root filesystem has ~1.5 GiB free. Once a package exists at `/tmp/helengine/linux/package`, re-run
  with `--player /tmp/helengine/linux/package/helengine_linux --content /tmp/helengine/linux/package`.
- The player threads seen were: main, 2 engine threads, and NVIDIA `[vkcf] Analysis`,
  `[vkrt] Analysis` and `[vkps] Update`. All are frozen. The boot pause happened while only the
  initial thread existed (inside `ld.so`). The 5 threads created afterwards were all inside the
  verified frozen set at the later pauses.
