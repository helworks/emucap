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
  turns it off): guest time is an emulated tick counter (a timebase read advances it 1 us, a
  `KeDelayExecutionThread` advances it by its interval without sleeping, each guest swap moves it
  to the next 1/60 s frame time; the guest system time starts at 2024-01-01). The 1 ms
  KeTimeStampBundle host timer and the host-paced vblank thread are off; the vblank is raised at
  each swap. A guest write of `CP_RB_WPTR` waits until the command processor has executed the ring
  (or stalls in `WAIT_REG_MEM`). The main thread parks before its first instruction for
  `start_frozen` (`pre_first_instruction`). Titles that run several guest threads at once are not
  covered: guest threads still run on host threads.
- `step` counts guest swaps on the command processor thread. In deterministic mode a frozen stop
  parks that thread at the swap while the kicking guest thread waits for it. Otherwise it parks
  the command processor and suspends every guest thread (Xenia's debugger pause, without pausing
  the audio system, whose `Pause()` waits on its worker), waiting for the global critical region
  with no time limit so the stop never leaves guest threads running.
- No savestates. Xenia's experimental `Emulator::SaveToFile` captures each running guest thread
  after `Processor::StepToGuestSafePoint`, which needs the stack walker, and
  `StackWalker::Create` is unimplemented on POSIX (`cpu/stack_walker_posix.cc` returns null), so
  the Linux build cannot capture thread state. Save and restore also pause the command processor
  through its own thread, the thread a frozen stop parks.
- Buttons: `a b x y up down left right start back lb rb ls rs guide` (XInput gamepad, user 0).
- Memory: `main` is guest physical memory (512 MiB, batch reads); `vm` is the title's 32-bit
  virtual address space (committed pages only).
- Registers: the main guest thread's `r0`-`r31`, `lr`, `ctr`, thread id and the guest thread count.
- `screenshot` captures the guest output image of the last swap (Vulkan presenter capture).
- emucap stops Xenia with SIGKILL and waits until the process is gone.
