# emucap: RPCS3 (PlayStation 3) producer

The pinned RPCS3 (`upstream.lock`, the commit of the Windows build v0.0.42-20013) is built with
emucap hooks; the producer from `adapters/_common/emucap_producer` runs inside RPCS3.
`emucap-rpcs3-host` is a wrapper that prepares a generation-owned profile and starts
`rpcs3 --no-gui <content>`.

## Build

```bash
adapters/rpcs3/build.sh              # EMUCAP_RPCS3_SRC=<checkout> reuses local objects
```

System LLVM (`BUILD_LLVM=OFF`), clang. `host/apply-hooks.py` edits the work tree only:

- `RSXThread`: `emucap_pause_after_flips()` exposes RPCS3's pause-after-N-flips frame advance;
  each emulated flip calls `emucap_rpcs3_on_flip`, which counts flips and keeps the displayed
  buffer, read from RSX local memory.
- `cellPad.cpp`: port 0 digital buttons come from the producer while it is connected.
- `rpcs3.cpp`: the producer starts before the Qt event loop.
- `Emu/CMakeLists.txt`: the two emucap sources, compiled with exceptions and without RPCS3's
  warning-as-error set.

## Machine files

PS3 firmware: install the operator's `PS3UPDAT.PUP` once into a directory and pass it as
`EMUCAP_RPCS3_FIRMWARE`:

```bash
adapters/rpcs3/work/build/emucap-rpcs3-host --install-firmware PS3UPDAT.PUP <firmware-dir>
```

`EMUCAP_RPCS3_CACHE` (optional) shares the PPU/SPU LLVM cache across generations.

## Behaviour

- Needs an X display (Xvfb works); `--headless` renders nothing. Vulkan renderer by default (llvmpipe OpenGL lacks GL_ARB_bindless_texture, which the RPCS3 GL backend needs)
  (`EMUCAP_RPCS3_RENDERER`), Write Color Buffers on.
- Self-paced producer: requests wait for the explicit boot result before the adapter becomes
  ready. With `start_frozen`, CLI autostart is suppressed and the machine remains in RPCS3's
  ready state before its first guest instruction; the first resume/step calls `Run(false)`.
  Runtime pauses wait for cooperative CPU actors through HLE, audited logical waits and
  VBlank/timer actors, followed by a separate RSX acknowledgement. In-flight host I/O stays
  active until it reaches a safe checkpoint; an upstream wait flag alone never acknowledges
  quiescence. `step(n)` uses pause-after-n-flips.
  Startup failures and cancellation are explicit errors.
  Savestates are not wired.
- Shader compilation is synchronous by default, avoiding eager shader-interpreter preloading
  with software Vulkan. Override with `EMUCAP_RPCS3_SHADER_MODE` and
  `EMUCAP_RPCS3_SHADER_THREADS`. Renderer names are quoted so `Null` selects RPCS3's null renderer.
- General deterministic scheduling of multiple PPU threads and SPUs remains unqualified
  in the public producer. Private causal-scheduler fixtures are described below; controlled
  startup alone does not establish repeatable replay.
- Buttons: `cross circle square triangle l1 r1 l2 r2 select start l3 r3 up right down left`.
- Memory: `vm` (32-bit guest space, mapped pages only) and `main` (main memory window, batch).
- `get_state` reports the first PPU thread's GPRs, PC, LR and CTR.
- `screenshot` is the flipped display buffer (A8R8G8B8) from RSX local memory.

Native pause/boot regressions cover cancellation, wakeups and deferred signal consumption.
The real threaded ELF fixture passed controlled entry, repeated frozen RAM/register reads,
two PPU workers with 16 atomic/time/sleep iterations each, joins 1/2 and stop while frozen.
An additional ELF exits a joinable worker before its parent calls join. It passed pause
in that zombie wait, resume/join with result 43 and stop while frozen; native hook tests
also cover spurious wakeups and cancellation before cleanup.
This fixture has no RSX context; VBlank delivery and general asynchronous producers still need
runtime coverage. Experimental scheduler code is not enabled by the build recipe.

### SPU capture and logical scheduler regressions

From the repository root, run `bash adapters/rpcs3/tests/test-spu-causal.sh`.
This self-contained suite requires a C++20 compiler with AddressSanitizer and
UndefinedBehaviorSanitizer. It checks typed SPU waiter queues, group fields,
explicit event-queue schema compatibility, per-class scheduling, six-SPU fairness,
queue reordering, dormant restart, retirement/join, and incomplete STOP transactions.
The legacy kernel fixture is retained only to verify rejection of old witnesses.

These tests cover passive capture and the logical core. They do not execute SPU
instructions in RPCS3, establish physical all-writer exclusion, or prove general
save/load. Public state support remains disabled pending complete kernel/device
coverage and native replay validation.

### Private Native SPU preparation

On Linux, run `bash /home/helena/dev/helworks-emu/emucap/adapters/rpcs3/tests/test-spu-native-preparation.sh`.
This repository-contained suite checks atomic DMA admission, opcode metadata,
maintained/watchdog birth seals, NoEH facade parsing, actual Host recipe composition,
effective cached compiler commands, and runtime-mode fallback branches. Its Native
objects and transfer bodies are explicit test fixtures; it does not start RPCS3.

The experimental builder accepts `--native-spu-vertical` only with its existing
MCP/Cold/class-collection/static/NoUSB/NoWD/Raw/SysIO/FXO/RSX/HLE owner pipeline.
Use `--native-spu-vertical-sdk` for syntax-only validation; it cannot be combined
with a linked build. Runtime selection additionally requires
`EMUCAP_RPCS3_NATIVE_SPU_VERTICAL=mailbox-dma-exit-v1`, the compiled ABI, and the
actual resolved static scheduler profile. Invalid selection or a later birth-seal
mutation rejects. The artificial MFC transfer-shuffling option must remain zero.

The prepared source path binds normal-group creation/start, inbound mailbox
publication, side-effect-free channel retry, Native GET/PUT byte transfers and
thread exit/join to the existing class-aware scheduler. One actually completed
instruction advances one logical tick; retry advances none. The timebase remains
80 ticks/us and is not cycle-accurate. DMA service return does not manufacture
command/tag completion. Foreign device work and controller publication are
excluded from an active opcode/transfer frame. C++ failure poisons observation
and retains the Core owner until the actual CPU cleanup seam.

Native source units keep their original `-fno-exceptions`; out-of-line adapter
wrappers own the exception guards. Unsupported channels, pending/list/atomic DMA,
raw/isolated/SPURS execution, interrupts, HALT, non-C++ escape and nested fast calls
reject explicitly in this increment. The component preparation gate does not establish linked Native SPU Guest execution.
Separate finite runtime evidence is described below; broader resource support and physical
VM/LS/reservation/all-writer exclusion remain pending. Public save/load remains disabled.

With the runtime mode absent, the original Native fallback branches and default
runtime semantic words are preserved. Replay identity nevertheless changes:
the new environment policy key is hashed even when absent. Previous checkpoint
binary compatibility is not promised.

### Replay identity admission regressions

Run `python3 adapters/rpcs3/tests/test-replay-identity-owned.py --evidence /tmp/rpcs3-identity-evidence`
from the repository root, choosing a fresh evidence directory. This compiles the
maintained owned production functions with the actual Common/Gate/Replay types and
exercises artifact identity, wire format, callback revocation, restart admission,
effective configuration and rejected legacy entry points. The runner and fixtures
are contained in the repository. It does not start a PS3 guest or establish complete
kernel/device witnesses. Identity compatibility does not snapshot mutable external
resources or permit replaying host side effects.

### Read-only file replay components

On Linux, run `python3 adapters/rpcs3/tests/test-vfs-replay.py --evidence /tmp/rpcs3-vfs-evidence`
with a fresh evidence directory. The repository-contained tests exercise sealed
memfd bases, descriptor/environment handoff across exec, process/thread ownership,
rollback, logical handles, recorded results, strict prefix replay and bounded codecs.
Destroying a Session revokes its prepared Work even when that Work retains actual
Base/Reader resources. The component regressions cover orphaned open/read/close and
replay work, including zero covered POSIX calls after destruction. This does not
claim cancellation of a live Native Call or an already-started backend operation.
The component gate does not exercise a guest syscall or enable filesystem/network
support. Native integration and broader resource coverage remain pending.

The repository-contained Native VFS policy gate is
`python3 adapters/rpcs3/tests/test-vfs-native-policy.py --evidence /tmp/rpcs3-vfs-policy`.
Use a fresh evidence directory. It compiles actual extracted build/preflight/policy
functions from both Host variants and checks explicit syscall admission. This is
a policy/component gate, not a linked Native Guest or VFS restart/replay proof.
The internal `--native-vfs` stage remains read-only, direct-syscall and limited to
64KiB per read; public state support remains disabled.

### Private runtime evidence, 7 December 2026

Execution control is a capability available from controlled boot; it is independent of
whether a title has reached a menu or scene. Private evidence does not widen the public
save/load contract.

The earlier binary `ca0eae8883fa6b68a2c5dd2465d7f1d05d98f6cd26a7426d72765a6a3cd4c1f2`
passed two fresh finite two-SPU runs: distinct coexisting LS payload witnesses, GET/PUT
tag results, exit/join and destruction. The two processes agreed on the 256 control bytes
and complete returned `get_state` reply. This is historical bounded execution evidence,
not an active-SPU checkpoint, whole-memory equality or restore proof. Its comparison is
`/home/helena/dev/helworks-emu/evidence/resume-20261206/spu-two-actors-comparison.json`.

The combined typed-bootstrap/SPU/VFS binary
`aefbec45d000a43ffb740a1db1482c370936c3e269f14220d3a9e96aead2be1c` now completed
the unchanged direct-syscall ELF in the private `hle-minimal-v1` diagnostic profile.
The guest checked all 25 syscall returns, completed the entire 64 KiB checksum and
committed its successful terminal marker. After acknowledged pause, three complete
observations agreed on the 4096 control bytes, payload SHA-256 and returned state;
each observation passed 93 contract checks. Stop completed. This closes the earlier
pre-verdict diagnostic gap on this binary, not general bootstrap/resource support.

Result: `/home/helena/dev/helworks-emu/evidence/continuation-linux/rpcs3-vfs-execution-resume-20261207-4/result.json`.
Independent result/driver binding: `/home/helena/dev/helworks-emu/evidence/resume-20261206/rpcs3-vfs-execution-resume-20261207-4-independent-summary.json`.

The preceding 180-second attempt was operationally inconclusive while the checksum
was still executing. The successful attempt used a measured 1200-second operational
budget; elapsed host time was never substituted for the guest marker. Native VFS
checkpoint/replay, active-SPU capture, general LLE/PRX/kernel/device/resource coverage
and public state support remain pending. The default development launcher was not repinned.
