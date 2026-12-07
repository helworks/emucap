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
On 2026-12-06 the same final binary also passed the strengthened nonzero
restart protocol: original, two loads and an independent-process load agree
at checkpoint frame 2 and after continuation to frame 4. Each endpoint includes
the real EXRPLY2 guest digest (all physical RAM, committed VM and allocation
metadata, PPC banks and the implemented logical scheduler/GPU/RNG witness),
the exposed CPU map and the PNG. Every observation saves twice and verifies
that the digest is stable and CPU/frame/image remain unchanged by saving.
Physical/virtual writes and held buttons restore through the journal.

The earlier proof-9 evidence remains separately retained. These checks
establish the exercised homebrew profile. General title-wide scheduling,
asynchronous device admission and independent periodic vblank remain open
as described above.

## Current DemoDisc execution check (2026-12-07)

The current rendering DemoDisc (games/x360/current-rendering.xex, SHA256
e63b390111bd44cbecf702938ffb3cedcfd9611fdb0fc5b824114d7695e302a4)
was exercised from controlled boot through the menu into Cube Test with the
immutable native binary SHA256
9b734b048dd60c7849174f62a18add38d385fb60e976ddfb7c61894e47236266.
The rebuild contains exactly three source deltas against the preceding proof:
the Xenia restart error-path fix and the reviewed current common producer CPP/H.
The old binary does not contain this fix.

At frame 445 and after continuation to frame 447, the original, two sequential
restart loads, and a load in an independent process agree on the real EXRPLY2
guest digest, exposed CPU map, sampled memory and PNG. The digest includes all
512 MiB physical RAM, committed VM bytes and allocation/protection metadata,
PPC banks and the implemented logical scheduler/GPU/RNG/clock witnesses; it is
not a claim to serialize every console device. Every endpoint saves twice and
checks that save preserves CPU/frame/image. Live UP, clear back to native input,
held AB, nonzero physical/virtual writes and their restoration were observed.

Evidence is under tests/evidence/demodisc-execution-native4 and
tests/evidence/demodisc-execution-native4-cross.
tests/evidence/execution-native4-artifact-comparison.json records 123 passing
artifact checks. The cross-process driver exits cleanly. The principal driver
completed every native comparison and stop, then reported a preserved
post-comparison harness error: an assertion incorrectly expected a return value
from Outcome.success. Its raw result is retained and explicitly classified by
the artifact comparison; it is not presented as a clean principal-driver exit.
The caller is corrected and both actual success callsites now have positive and
operational-cancellation regressions. The earlier native3 operational timeout
remains inconclusive and is not used as completed proof.

restart_for_load now owns strings across environment changes, checks all three
environment updates, and restores prior present/unset/empty values on failure.
The extracted actual method passes 26 rollback/real-exec checks, including
partial update failures. tests/run-execution-regressions.py passes all 12 suites,
including the four success-publication checks, without rebuilding the emulator.

This is bounded evidence for this DemoDisc/build/profile. General scheduling,
asynchronous device admission and independent periodic vblank remain open.
Public stepping remains swap/frame based, not instruction stepping. Restart
replays the same artifact; changed-code rerun and hot reload are not established.
CPU Tracing names the current control/inspection target with partial tracing.
GPU Tracing is a separate planned target and is not implemented by this work.

## Input journal allocation failure (2026-12-07)

The Xenia button writer now records the replay event before its non-throwing
atomic pad store. A failed journal allocation previously left the Native button
changed while Common rejected the request and the replay log omitted the effect.
The correction is local to the existing boundary-owned writer and preserves the
payload format. It does not introduce a new owner or cross-thread input contract.

The actual extracted button/log bodies, linked to the real common Producer
input ingress, pass 19 checks with two controlled allocation faults. Failed held
input and release preserve the pad, journal and Common observable mask; retry
succeeds without a lost or duplicate event. Invalid button/port/step and terminal
stop rejection remain covered. The preserved old source fails the same test.
All 13 local adapter regression suites pass. Sources/extraction boundaries and
before/after hashes are recorded in tests/evidence/input-journal-review.json.

This is source/component validation: the frozen native binary from the DemoDisc
proof above predates this increment and was neither rebuilt nor rerun. The
existing Common compatibility ingress still does not promise atomic rollback of
legacy device effects on concurrent revocation; socket disconnect reconnects,
rather than certifying request cancellation. Those broader lifecycle semantics
are not promoted by this test. The physical/virtual writers' memcpy-before-log
allocation ordering remains a specifically recorded follow-up audit point.

## Replay journal preparation and restart file (2026-12-07)

The restart journal is now state.replay inside the exclusively created mkdtemp
profile. A real POSIX writer/exec test preserves an unrelated sibling sentinel
and verifies the path actually consumed after exec: 29 checks pass.

Physical and virtual Region writers validate the full destination before
preparing the complete replay event, then perform the non-throwing byte copy.
Payload allocation or journal-vector growth failure preserves RAM and the prior
journal; retry publishes one complete event. Bounds use subtraction to reject
address/length overflow. Actual extracted callbacks and Common request executor
pass 54 checks (four allocation faults, both domains, zero/overflow/exact limits,
protected/uncommitted pages). Backing memory/protection/frame are explicit test
fixtures; these tests do not emulate a Native Guest. All 14 local suites pass.

Exact source/test snapshots and RED/GREEN receipts are in
tests/evidence/final-local-fixes/receipt.json. The incremental Native build
30232aea6f72c72cf966a50c27d3279399b2464c449a7b37fbe531d279d4135f
compiled these local changes, but its Guest proof is deliberately held while
the shared restore-handoff error paths are reviewed. No default binary is repinned.

EXRPLY2 and the current outer producer framing do not explicitly fingerprint
content/build/profile. Replay digest validation occurs after the configured
title has executed; it is not pre-execution identity admission. The proof driver
pins actual Native/Core/XEX hashes externally. Programmatic public probe
(snapshot + positive frame offset + read) will be checked only if the fixed Core
advertises its schema; this is not a persistent timeline cursor. Changed-code
rerun, hot reload and full instruction tracing remain absent as recorded in
tests/evidence/execution-capability-gaps.json.

## Clean current DemoDisc proof (final shared handoff, 2026-12-07)

The final native binary is
d778b3bc83367251ddc5f7e8040885aac5c780b94f5ae96cb587afb25f4cc5b3,
with local Xenia source 40205a945cece66551b26ab54e435fc09af0d0d06edbb59401f0a9935d513179
and reviewed Common source
2cf197638db31a7dfccc9caf184218058813e9ce11107f2aad11c2f0e9d0d92e.
Its frozen bundle and source snapshots are recorded in
tests/evidence/execution-final-native-provenance/receipt.json.

Both new drivers exit 0: tests/evidence/demodisc-execution-final1/result.json
and tests/evidence/demodisc-execution-final1-cross/result.json. The original,
two sequential restores and an independent-process restore agree at 445/447
on real full guest witnesses, exposed CPU state, sampled RAM and PNG. Held
input plus physical/virtual mutations restore; repeated saves preserve the
frozen observation. Nine actual public invalid requests (including malformed
restore) reject without endpoint/input/generation mutation. The public
debug/probe operation was advertised by the fixed Control Core, restored
snapshot 447 and advanced one frame to 448; its read and full endpoint match
the original executed 448 endpoint. This is programmatic frame navigation,
not a persistent timeline cursor or changed-code replay.

The independent strict artifact gate passes 145 checks in
tests/evidence/execution-final-artifact-comparison.json. It accepts no legacy
post-comparison error. Both stops complete, with no operational timeout or OOM;
evidence is about 6.2 MiB without raw full-RAM dumps. All 15 local suites pass
against the same final Common source. The old native3 timeout and native4
post-comparison error remain historical and are not used as the clean result.

A separate rollback limitation remains: restart_for_load formats some errors
after failed setenv/exec before its manual Native-variable rollback. A C++
bad_alloc during that formatting could skip this rollback. The 29 POSIX tests
do not inject that allocation failure and do not prove general OOM rollback.
The Common handoff guard protects its own HANDOFF/FD, not those three Native
variables. A dedicated exception-safe RAII follow-up remains necessary.

This final proof retains the content/build/profile admission and general
scheduling limitations above. After qualification, root authorized freezing the local work/build/xenia_canary
symlink to the immutable d778 bundle. It already resolved to these exact bytes
through the mutable cache; wrapper/profile/flags/build-id remain byte-identical.
The backup/readback is in tests/evidence/local-launcher-pin-final/receipt.json.
No public capability flags were changed.
