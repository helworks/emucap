# emucap: Cemu (Wii U) producer

The pinned Cemu 2.6 (`upstream.lock`) is built with emucap hooks; the producer from
`adapters/_common/emucap_producer` runs inside Cemu. `emucap-cemu-host` is a wrapper that seeds a
generation-owned profile and starts Cemu with `-g <title>`.

## Build

```bash
adapters/cemu/build.sh               # EMUCAP_CEMU_SRC=<recursive checkout> reuses local objects
```

Without vcpkg, against distro packages. The script builds the pinned fmt 10.2.1 into the work
tree (newer fmt rejects Cemu's format strings), uses `cmake/hidapiConfig.cmake` for the distro
hidapi, compiles with GCC (clang 21 rejects fmt's consteval format strings in Cemu's precompiled
headers) and appends SPIRV-Tools to the link. `host/apply-hooks.py` edits the work tree only:

- `OpenGLRenderer::SwapBuffers`: in a managed launch, reads the TV frame back and calls the
  producer boundary (`emucap_cemu_tv_swap`).
- `vpad.cpp`: channel 0 GamePad buttons come from the producer while it is connected.
- `glFunctions.h`: loads `glReadBuffer`/`glReadPixels`.

`host/apply-det-hooks.py` adds the deterministic mode (`host/emucap_cemu_det.cpp`); every edit is
gated on `EMUCAP_DETERMINISTIC`, which the wrapper sets for managed launches:

- CPU: single-core interpreter only; the guest time base (`OSGetTime`, the time base register,
  DEC) counts interpreted instructions plus idle time instead of reading the host TSC. When no
  guest thread is runnable, each scheduler pass advances 50 us of guest time.
- GPU lockstep: the GPU thread processes commands only during a turn the CPU grants at every
  scheduler pass and ends the turn at its next wait point (no command data, a register/memory
  wait, a flip wait, or the periodic check every few hundred commands). Vsync (59.94 Hz) is raised
  from guest time and delivered at the start of a turn. Occlusion queries and texture readbacks
  are always waited for, so their results reach guest memory at a point fixed by the command
  stream.
- IOSU: after a guest IPC submission, after every HLE call and at every scheduler pass the CPU
  waits until every IOS message queue is drained and every IOSU service thread waits for work
  again; IOSU timers fire from guest time. A reply therefore always lands at the same guest
  instruction.
- AX audio frames are queued every 3 ms of guest time regardless of the host audio device.
- The RTC origin is `EMUCAP_FIXED_TIME` (default 1700000000) in UTC, and the account UUID comes
  from a fixed seed.
- `EMUCAP_DET_TRACE=1` logs the determinism counters at every scheduler pass, IOSU message and
  frame boundary to stderr, so two runs can be diffed to the first diverging pass.

## Machine files

None for unencrypted homebrew (`.wuhb`, `.rpx`). Encrypted titles need the operator's `keys.txt`
(`EMUCAP_CEMU_KEYS`); nothing is distributed.

## Behaviour

- Needs an X display (Xvfb works); OpenGL renderer.
- `step` counts TV buffer swaps the GPU makes during its turns. A frozen stop parks the GPU thread
  at the swap; because the CPU only runs between GPU turns, that stops the whole machine.
- `launch(start_frozen: true)` parks on the CPU scheduler thread before the first guest
  instruction.
- A `start_frozen` cold boot followed by the same inputs gives identical screenshots and guest
  memory in every launch. The interpreter is slow (about 10 frames per second for the demo disc
  menu under llvmpipe).
- In deterministic mode, savestates record inputs and memory writes from the controlled start.
  `load_state` restarts Cemu with a fresh profile, replays to the saved frame, and verifies a
  digest of accessible MEM1/MEM2 before returning frozen. Restoring takes about as long as the
  original run. The Control connection remains active throughout the replay.
- Files use the current game and deterministic settings; external media is not restored. A
  replay whose memory digest differs exits with an explicit divergence error instead of claiming
  a restored state. CPU register capture is not implemented; `get_state` has no PPC registers.
- The wrapper turns off Cemu's overlay and notifications so the read-back frame holds only guest
  output.
- Buttons: `a b x y left right up down zl zr l r plus minus` (Wii U GamePad, port 0).
- Memory: `vm`, the guest effective address space (MEM2 at 0x10000000, MEM1 at 0xF4000000);
  inaccessible ranges fail.
- `screenshot` is the TV output read back before the swap.
