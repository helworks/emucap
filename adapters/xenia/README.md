# emucap: Xenia Canary (Xbox 360) producer

The pinned Xenia Canary (`upstream.lock`, Linux build) is built with emucap hooks; the producer from
`adapters/_common/emucap_producer` runs inside Xenia. `emucap-xenia-host` is a wrapper that points
Xenia's storage, content and cache roots at the launch generation and starts it with the title.

## Build

```bash
adapters/xenia/build.sh              # EMUCAP_XENIA_SRC=<local clone> avoids a fresh GitHub clone
```

Uses `xenia-build.py build --config=release --cc=clang --target=xenia-app` (clang 21 in
`emucap-new-build:v2`). Submodules are fetched shallowly from their upstream URLs.
`host/apply-hooks.py` edits the work tree only:

- `pm4_command_processor_implement.h`: after every guest swap packet (`XE_SWAP`, right after
  `IssueSwap` refreshed the guest output image) the command processor thread calls
  `g_emucap_swap_hook`, the producer boundary.
- `input_system.cc`: while the producer is connected, user 0 reports a connected gamepad whose
  buttons come from the producer; other users and Xenia's own drivers are untouched.
- `app/CMakeLists.txt`: adds the producer sources and zlib to `xenia_canary`.

## Machine files

None for an unencrypted homebrew `.xex`. Retail discs and packages are the operator's own media.

## Behaviour

- Needs an X display (Xvfb works) and a Vulkan device (Mesa lavapipe works). The wrapper selects
  `--gpu=vulkan --apu=nop --hid=nop --discord=false --mute=true`.
- Deterministic mode (`host/apply-det-hooks.py`, on by default; `EMUCAP_XENIA_DETERMINISTIC=0`
  turns it off): `host/apply-scheduler-hooks.py` adds a central execution token while
  retaining native guest stacks, a side-effecting HIR poll before every PPC instruction,
  logical event/semaphore/mutant waits, virtual timers/APC alerts, and CP active/idle/memory-wait
  handoff. Guest time observes instruction progress; delays block only the caller. The epoch
  starts at 2024-01-01. I/O publication reservations specify a virtual due boundary and park
  dispatch there until native completion, so host arrival cannot move that boundary or let a
  timeout overtake it. A guest write of `CP_RB_WPTR` waits until the command processor drains
  the ring or parks in `WAIT_REG_MEM`. The main thread parks before DLL callbacks, queued APCs
  and its entry-point instruction for `start_frozen` (`pre_first_instruction`). The host
  KeTimeStampBundle timer and host-paced vblank are off; vblank currently remains tied to swap.
  The Helengine replay checks below pass with these scheduler changes. Complete asynchronous device admission,
  independent periodic vblank and general title-wide scheduling remain open; strict replay
  rejects divergent state.
- Under the deterministic guest token, unregistered or unsupported wait targets and
  completion-port waits return `X_STATUS_NOT_SUPPORTED` (`0xC00000BB`). Invalid wait arrays,
  counts and types return `X_STATUS_INVALID_PARAMETER` before lookup or consumption.
  Signal-and-wait validates both operands before signaling and propagates a failed mutant
  release. These paths never fall back to a native wait or host deadline. Native host-control
  waits without the guest token and behavior outside deterministic mode retain the native path.
- Each reached PPC poll emits a five-byte call to a shared native helper and charges one
  instruction immediately, including branches, calls, exits and time observations. The helper
  preserves the allocated vector registers, flags and MXCSR. Cache placement checks code,
  unwind and data capacity and native commit success before copying or publishing addresses.
  An unhandled native POSIX fault restores the default signal action and terminates.
- Deterministic guest entropy exports `XeCryptRandom` and `NetDll_XNetRandom` use a logical
  byte stream. Its buffered state joins the strict replay digest alongside scheduler actor
  IDs, queues, priorities, budgets, waits, virtual deadlines/events and CPU cursor, GPU
  registers, CP ring state and the `RtlRandom` table. Native pointers and completion arrival
  readiness are excluded. Legacy behavior outside deterministic mode is retained.
  The bounded entropy audit found no implemented XAM GUID export in this pin. Optional
  user-created profile IDs still use host entropy; that creation workflow is outside the
  current fresh-default-profile proof.
- `step` counts guest swaps on the command processor thread. In deterministic mode a frozen stop
  parks that thread at the swap while the kicking guest thread waits for it. Otherwise it parks
  the command processor and suspends every guest thread (Xenia's debugger pause, without pausing
  the audio system, whose `Pause()` waits on its worker), waiting for the global critical region
  with no time limit so the stop never leaves guest threads running.
- In deterministic mode, savestates contain a replay log of buttons and physical/virtual memory
  writes. Loading restarts Xenia in a fresh generation profile, replays the log and checks guest
  memory, allocation/protection metadata, registers and virtual time before completing the load.
  A divergent replay fails explicitly. The original title and external media must remain
  available (`xenia.state-load.external-media`); the snapshot does not embed them.
  Outside this mode savestates remain unavailable: the upstream capture requires a stack walker
  that is unimplemented on POSIX, and pauses the command processor from its own thread.
- Buttons: `a b x y up down left right start back lb rb ls rs guide` (XInput gamepad, user 0).
- Memory: `main` is guest physical memory (512 MiB, batch reads); `vm` is the title's 32-bit
  virtual address space (committed pages only).
- Registers: the main guest thread's `r0`-`r31`, `lr`, `ctr`, thread id and the guest thread count.
- `screenshot` captures the guest output image of the last swap (Vulkan presenter capture).
- emucap stops Xenia with SIGKILL and waits until the process is gone.

The replay payload codec has a standalone regression test:
`adapters/xenia/tests/test-replay.sh`.
Protected memory reads and fresh restart profiles are covered by
`sh adapters/xenia/tests/test-digest.sh` (Linux).
The controlled-start ordering test exercises the patched `XThread::Execute` prefix:
`sh adapters/xenia/tests/test-entry.sh [patched-xenia-checkout]`.

Dispatcher semantics and native completion ordering are covered by
`sh adapters/xenia/tests/test-scheduler.sh`. Reproducible application to the pinned
source and incremental hook reapplication are checked by
`python3 adapters/xenia/tests/test-scheduler-hooks.py`.

## Validated replay profile

The Helengine homebrew profile passed native restart replay on 2026-10-27:
two strict loads at frame 0, two strict loads at frame 2, continuation after
each load, and loading/continuing in an independent process. Comparisons cover
all 512 MiB of physical RAM, committed virtual pages including NOACCESS pages,
allocation metadata, PPC context, logical clocks, scheduler and device witnesses,
held buttons, memory writes and the rendered image. Unsupported pending callbacks
or wait targets fail explicitly rather than using host timing.

The final binary also passed the real MCP `analysis.verify_determinism` memory
observation with two input replays from an entry snapshot. Its SHA256 is
`c523ae37cef3e0fab41f3a07619314195396bd25ad7800e11d60cd0e5eb025a1`.
Native frame-2 evidence used the preceding frozen binary and is retained
separately; it is not attributed to the final binary. These checks establish
the exercised profile. General title-wide scheduling, asynchronous device
admission and independent periodic vblank remain open as described above.
