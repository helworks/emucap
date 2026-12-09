# Vita3K deterministic continuation adapter

The pinned Vita3K `92bda548f3aa0691102471a72725587e00676383` uses Dynarmic and the SDL
frontend. The managed wrapper enables cooperative guest scheduling, controlled start, and
validated restart save/load by default. The supplied Helengine VPK passed native producer-wire
and MCP replay proofs, including two loads and independent-process continuation in each path.

## Build

Reuse the prepared cache through the parent-owned bounded Linux runner:

```bash
bash /home/helena/dev/helworks-emu/harness/continuation/linux-run.sh vita-build \
  bash adapters/vita3k/build.sh
```

`build.sh` preserves an already prepared checkout at the exact source pin. Set
`EMUCAP_VITA3K_CLEAN=1` only to deliberately recreate the prepared source. Default build jobs: 2.
The adapter owns all hooks and payload helpers; the ignored `work/Vita3K` receives their copies.
Hook application is exact and idempotent, including file timestamps, against the pinned source.

## Machine profile

`EMUCAP_VITA3K_PREF` names the operator's preference tree containing `os0/`, `vs0/`, `ux0/`, etc.
The wrapper copies it into each generation and each replay restart. It uses software-compatible
OpenGL, SDL dummy audio, UTC, and disables host-timed shader/performance overlays. Original
firmware/content/profile files are not modified or distributed.

The following defaults are installed in the managed wrapper:

- `EMUCAP_VITA3K_DETERMINISTIC=1`: cooperative scheduler and controlled entry.
- `EMUCAP_VITA3K_REPLAY_EXPERIMENTAL=1`: save/load. The historical variable name remains a
  compatibility/debug switch; normal managed launches need no experimental environment override.

Setting either variable to `0` explicitly opts out of its feature. Legacy scheduling is
nonrepeatable and has no controlled start or restart states.

- `EMUCAP_VITA3K_BATCH_WINDOWS="base+size[,base+size...]"` (optional, controlled scheduler only):
  fixed guest ranges the operator declares for the running title. Each becomes a read-only
  `read_memory_batch` window `ram_<base hex>` in `memory_batch_capability`, which makes the
  server Timeline available. Windows are 4-KiB aligned, above the null guard, below 4 GiB and
  disjoint; one malformed item rejects the whole declaration (no windows, reason in
  `capability_notes.memory_batch`). A window read fails while any page of the span is
  unallocated, so windows must be ranges that stay allocated from the frame where the timeline
  starts; guest memory outside them is not in a batch digest. Without the variable there are
  no windows: Vita allocations change during play, and the windows are fixed at connection.

## Execution and state

One guest owner covers Dynarmic execution and HLE, with Vita priority and stable turn/UID ties.
Blocking guest waits release all recursive ownership; deadlines and timers use virtual time.
Dynarmic instruction ticks and idle deadline advancement drive the guest clock. Vblank follows
an absolute rational 60-Hz schedule. GPU batches acknowledge completion before guest execution
continues; GXM callbacks are enrolled by their submitting guest and use the callback thread's
actual end event. Audio is a timed null sink. RTC, per-UID RNG and filesystem metadata use the
reproducible machine profile. No host deadline supplies a guest completion result.

Native GXM context/program/patcher/sync/render-target payloads live in typed host-side storage
keyed by their original guest handles. Native command records also live outside guest RAM.
Actual guest byte reads and the allocated-RAM witness remain unchanged and unmasked.

The controlled entry precedes every library `module_start` and main guest instruction. `step`
counts virtual vblanks. `get_state` reports every thread's ARM GPRs, 64 VFP words, CPSR/FPSCR and
TPIDRURW/TPIDRURO, retaining the lowest-ID thread's `cpu.*` aliases. The `user` memory region is
limited to allocated guest pages; the protected null guard is rejected. Readback tickets
acknowledge actual OpenGL images, including black frames. Inputs are controller port 0:
`cross circle square triangle select start up right down left l r`.

With the Vulkan profile, readback follows the native window swap. A completed render attempt
before the guest creates its first display surface acknowledges its scheduler ticket without
publishing an invented image or incrementing the presented-image counter. A failed readback of
an existing surface remains unacknowledged. This allows controlled startup to reach the first
real framebuffer without releasing guest execution outside the scheduler.

`patches/0001-vtst-writeback.patch` preserves the USSE VTST arithmetic result when its writeback
bit is set, in addition to the existing predicate result. Shader cache version 16 prevents reuse
of translations produced before this fix. Native rendering evidence covers the captured F32
VMAX instruction; it does not certify every packed/integer format or channel combination.

Savestates are restart journals of held input and public memory mutations. Load execs a fresh
process/profile, replays real guest events, then validates all accessible allocated RAM, every
ARM/VFP/TLS context, guest time, held input and image before returning success. Replay takes as
long as that guest prefix requires. A witness mismatch exits 70 before a successful load reply.

## Verification

`tests/run.sh` covers scheduler priority/ties/waits/recursive ownership, replay payload rejection,
protected-null-page memory scans, native opaque-handle lifetime and const/nonconst aliasing,
and fresh pinned-source hook application with byte/mtime idempotence.
Same-UID recursion is restricted to the actual owning host thread. The ownership regression
observes the real admission predicate through an instrumented condition-variable transport;
it checks foreign-host rejection, same-host recursion and subsequent handoff without sleeps
or host timeouts. This component test is not a claim that every Native callback path has run.
It also checks the native Vulkan capture callback and its no-surface bootstrap behavior.
When the prepared Vita3K checkout is present, it compiles the actual VTST/helper/ALU methods
with a numeric SPIR-V builder double and checks the real shader-cache lookup function across
the cache-version change. These source tests print an explicit skip when the checkout is absent;
they do not replace native GPU qualification or establish full instruction-set conformance.

The Linux proof suite uses direct Xvfb display-fd readiness and actual terminal guest events:

```bash
bash /home/helena/dev/helworks-emu/harness/continuation/linux-run.sh vita-suite \
  bash /home/helena/dev/helworks-emu/harness/continuation/vita-run.sh \
  bash /home/helena/dev/helworks-emu/harness/continuation/vita-proof-suite.sh UNIQUE_TAG
```

The suite enables default save/load only after two strict native loads and an independent native
load have passed, then checks two MCP loads, independent MCP continuation, and a deliberately
corrupted expected witness. `vita-verify-evidence.py TAG` independently SHA-256s every captured
allocation byte and compares CPU/image/clock/input across all six successful restores.

Current evidence and coverage limits: `emucap-reports/vita-parallel.md`. These proofs cover the
supplied Helengine game/profile on Linux software OpenGL; they do not establish all-game or
cross-platform determinism. Deferred GXM, thread teardown/reclamation and external devices
remain outside this fixture's coverage.


### Restart preparation failures

Restart preparation snapshots the replay/count/generation environment before changing it.
A failed environment update does not reach exec. If exec fails, the original presence and
values (including empty values) are restored; the original error is retained. A rollback
failure is reported as an additional error rather than a successful load. This does not
qualify continued checkpoint publication after a failed rollback; that session requires
operator review/relaunch. No process-termination or scheduler policy is changed here.

The test tests/test-restart-transaction.py compiles the actual adapter restart body, Common
atomic writer, replay codec and scheduler with an explicit Native shell fixture. It exercises
real ENOENT exec failures, each injected environment-update failure, presence/empty
preservation, errno preservation, rollback diagnostics and rejection before exec. These
component tests do not replace a new Native build or Guest proof of this error path. The
earlier 6-restore/6-endpoint runtime proof remains evidence for its exact recorded binary.

### Exclusive restart journal and controlled write preparation

Restart now requires an exclusively created profile directory: an existing file, directory or
symlink is rejected before any environment change or exec. The replay journal and its atomic
writer temporary live inside that directory as restart.replay; an operator checkpoint beside
the profile is never the publication target. The restart test retains its 18 environment modes
and adds seven existing-profile/sibling-checkpoint cases, using real mkdir and atomic writes.

In controlled mode, public RAM writes prepare the complete Event and reserve journal capacity
before Native effects. They invalidate JIT ranges while the entry/vblank owner still excludes
guest execution, then copy RAM and commit by Event's statically verified nonthrowing move.
An exception during preparation or any CPU's cache mark leaves RAM and published journal
unchanged; cache-internal invalidations may be partial and are not rolled back. Retrying the
write performs all cache marks again. The explicit uncontrolled profile retains its original
copy/invalidate order and receives no new atomicity or deterministic guarantee.

The mutation source test compiles the real region writer, input setter, kernel/CPU/Dynarmic
invalidation bodies and Boost/atomic headers. It checks allocation failures, faults before and
after each of four CPU cache marks, retry, no allocation after the cache stage, no Guest
Run/Step calls, legacy order and overflow/null ranges. Native RAM/thread shells and injected
failure points remain explicit fixtures; these component tests require the prepared pinned
checkout and do not qualify a new Native binary. The input setter already journals before
publishing held buttons and was left unchanged.


### Native qualification of the incremental closeout (2026-12-07)

The two changed frontend TUs were rebuilt in the existing pinned cache with Common
2cf197638db31a7dfccc9caf184218058813e9ce11107f2aad11c2f0e9d0d92e.
The resulting Native SHA-256 is
66918d65c184a40eda9039a2a96bcda7883eb62946336495edae905862211da0.
New producer-wire menu and MCP pre-first-instruction proofs compare the original,
two loads and a separate process: six complete restores and six complete continuation
endpoints. Actual process /proc executable identity and SHA were checked; witness
corruption and null-guard replay were rejected at their intended seams, and all four
MCP stops completed. Full dumps remain losslessly readable in gzip (798281728 original
bytes, 295 files); extra frozen endpoint saves retain independently read full-RAM digests.
Frame zero has no framebuffer; it is not represented as an invented black screenshot.

The wire collector's daemon-exit metadata race was separately reproduced and fixed in a
private driver by joining its observer before interpreter exit. Empty historical records
were retained, and wire/cross were rerun under new tags with complete teardown records.
That SIGKILL is infrastructure cleanup after frozen observations, not a Guest verdict.

Evidence: work/closeout-20261207/runtime-receipt.json, runtime-verification.json and
runtime-artifacts.json; final wire tags are closeout-20261207-wire-final/cross-final.
The default binary alias was promoted only after this qualification; the prior 5929 binary
remains preserved. No new public API/capability was enabled. Scope remains DemoDisc VPK
82a1d06ad7e8ef2138bb2408b3d0a7a08806dfadb33b30c7c837f9e8eaaab908 and managed
Linux OpenGL software, not general Vita titles, instruction stepping or changed-code rerun.

A failed restart after exclusive directory creation retains its own profile/journal.
Environment rollback restores the old count, so an identical retry may collide with that
retained restart-N. This is a factual retry gap, not complete restart atomicity.
