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

Savestates are restart journals of held input and public memory mutations. Load execs a fresh
process/profile, replays real guest events, then validates all accessible allocated RAM, every
ARM/VFP/TLS context, guest time, held input and image before returning success. Replay takes as
long as that guest prefix requires. A witness mismatch exits 70 before a successful load reply.

## Verification

`tests/run.sh` covers scheduler priority/ties/waits/recursive ownership, replay payload rejection,
protected-null-page memory scans, native opaque-handle lifetime and const/nonconst aliasing,
and fresh pinned-source hook application with byte/mtime idempotence.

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
