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

`host/apply-wuhb-hooks.py` also preserves the requested parent directory while
resolving WUHB directory/file hash collisions. Both clean builds and the
incremental continuation preparation apply this reader fix; archive contents
are unchanged. `python3 adapters/cemu/tests/test-wuhb-reader.py` exercises the
production reader with colliding same-named files and directories.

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
- IOSU: kernel messages and legacy IOCTLs share a logical FIFO dispatcher. Only the oldest
  submitted ticket owns service work; ownership is released before a blocking/next ready
  receive or after legacy completion. Dispatch waits never hold the IOS global mutex. After
  IPC/HLE and at scheduler passes the CPU waits for the queue and active owner to drain.
  IOSU timers fire from guest time. Missing ownership, delayed external replies, multiple
  consumers of a service queue, full blocking sends and legacy timed receives fail explicitly.
- AX audio frames are queued every 3 ms of guest time regardless of the host audio device.
- The RTC origin is `EMUCAP_FIXED_TIME` (default 1700000000) in UTC, and the account UUID comes
  from a fixed seed.
- Host-driven vsync enable/callback paths are suppressed in deterministic mode. IOSU services
  retain their ticket across polling/invalid receives; ready receives acquire their next FIFO
  ticket. NFC removal's 1500 ms duration counts guest milliseconds.
- The managed deterministic profile is offline. Online availability is false; FPD session,
  notification and expiry work and NIM downloads are disabled. ACT network lookup/token, raw
  socket/DNS, HTTP request creation, BOSS network tasks/waits and NFC file insertion fail
  explicitly. VPAD exposes recorded buttons and neutral sensor values independently of host
  focus/polling; rumble is a deterministic no-op. WPAD and microphone are unavailable, and
  host microphone samples are discarded.
- `EMUCAP_DET_TRACE=1` logs the determinism counters at every scheduler pass, IOSU message and
  frame boundary to stderr, so two runs can be diffed to the first diverging pass.

## Machine files

None for unencrypted homebrew (`.wuhb`, `.rpx`). Encrypted titles need the operator's `keys.txt`
(`EMUCAP_CEMU_KEYS`); nothing is distributed.

## Behaviour

- Needs an X display (Xvfb works); OpenGL renderer.
- `step` counts TV buffer swaps the GPU makes during its turns. A frozen stop parks the GPU thread
  at the swap while the CPU scheduler waits for that turn to end; tracked IOSU work has settled.
- `launch(start_frozen: true)` parks on the CPU scheduler thread before the first guest
  instruction.
- Repeated controlled boots/replays are validated with a homebrew fixture. This does not prove
  general console determinism. Tracked IOSU work is serialized and the external event sources
  above are disabled/rejected; unreviewed hardware paths and broader title/driver combinations
  still need coverage. Fixed external media remains an explicit replay constraint.
- In deterministic mode, savestates record inputs and memory writes from the controlled start.
  `load_state` restarts Cemu with a fresh profile, replays to the saved frame, and verifies a
  digest of accessible MEM1/MEM2 **and** a canonical PPC context/cycle digest before returning frozen. Restoring takes about as long as the
  original run. The Control connection remains active throughout the replay.
- Files use the current game and deterministic settings; external media is not restored. A
  replay whose memory digest differs exits with an explicit divergence error instead of claiming
  a restored state. `CEMURPL2` payloads require PPC validation; older v1 payloads are rejected
  explicitly. The outer producer savestate container is unchanged.
- Deterministic `get_state` exposes real saved Cafe usermode PPC contexts, copied under the
  scheduler lock before each GPU turn and controlled entry. The default bank is the last
  yielded thread (lowest active guest address at entry): PC, r0..r31, CR/LR/CTR/XER, FPSCR,
  raw paired FP banks, GQR0..7 and UPIR. `cpu.thread.<guest-address>.*` contains every active
  context in address order; instruction count, cycles, TB and DEC bases are also captured.
  This is the interpreter's virtualized guest-thread register bank, not a low-level snapshot
  of all Espresso hardware. Host pointers, padding and JIT scratch are excluded.
- The wrapper turns off Cemu's overlay and notifications so the read-back frame holds only guest
  output.
- Buttons: `a b x y left right up down zl zr l r plus minus` (Wii U GamePad, port 0).
- Memory: `vm`, the guest effective address space (MEM2 at 0x10000000, MEM1 at 0xF4000000);
  inaccessible ranges fail.
- Batch reads (deterministic mode): `read_memory_batch` and `memory_batch_capability` expose two
  fixed read-only windows, `mem1` (32 MiB at 0xF4000000) and `mem2` (1 GiB at 0x10000000), the
  same ranges the restart-replay digest covers. Cemu maps both in full for the running title and
  never remaps them, so they are readable at every frozen stop from the controlled start; a read
  of an unmapped span still fails. The other guest areas (module text, RPL loader, FG bucket,
  tiling aperture, shared area, overlay, locked caches) are only in `vm` and are not part of a
  batch digest. These windows make the server Timeline available; one full digest reads
  1,056 MiB in 16,896 requests of 64 KiB.
- `screenshot` is the TV output read back before the swap.

Native checks: `bash adapters/cemu/tests/test-cpu.sh`,
`bash adapters/cemu/tests/test-replay.sh`, `bash adapters/cemu/tests/test-ios.sh`,
`python3 adapters/cemu/tests/test-det-hooks.py`, and `python3 adapters/cemu/tests/test-det-policies.py`.
The latter compiles exact transformed function bodies with stub dependencies and checks both
baseline failure and fixed behavior; it is not a full-console integration test.

The current Linux WUHB-reader binary (`72cfe57e418eb09bf42b24b36b81fbf1c45909499d8c5371bde7c61f64561bd6`)
passed the existing homebrew replay protocol again on 2026-12-06: original,
two loads and an independent-process load agree in full accessible MEM1/MEM2
and saved PPC context/cycle digests plus the PNG at frames 322, 326 and 344.
The CPU-only digest mutation is rejected while RAM agrees. This extends the
bounded fixture evidence to the later reader binary and current package;
the general-console limitations above remain.
