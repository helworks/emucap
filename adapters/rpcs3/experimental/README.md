# Private native RPCS3 development

These sources develop logical CPU scheduling and native observation against
RPCS3 pin `2d103407f8715a4feff64012bd2d195878965822`. Public state support remains
disabled. Complete PS3 witnesses and restore/replay are still open work.
The observed Helengine menu and input sequence are described below.

The validated clock profile uses static PPU decoding, the Null renderer and
an empty RSX FIFO. It covers real PPU thread creation/atomics/sleep/join, native
one-shot/periodic timers and raw-context VBlank events. HLE VBlank, active FIFO
ordering, SPU execution and other renderers are not approved by these proofs.
The clock proof retains the original SPU LLVM/precompilation configuration;
it is separate from the static runtime profile below.

The private static runtime profile seals the actual resolved configuration
after fixups and before FXO construction. It requires static PPU/SPU decoding,
SPU cache and LLVM precompilation disabled, and profiling/debug work disabled.
Restore and directory-scan modes reject before their effects. Two fresh cold
processes agree with binary SHA256
`2c1d71173d591fc6c3646649260e4b9a188bdec0894e454f92f056abb0396d28`.
Each of four checkpoints captures 144722 runtime words covering interpreter
bindings, idle compiler/debug workers, empty JIT maps and CPU limits. Eight
native trace errors are empty. The 134-input receipt is retained under
`evidence/continuation-linux/rpcs3-native-static-runtime-v2-source/manifest.json`
in the surrounding workspace. This proves those runtime subsets; full FXO
admission and complete witnesses remain closed.

The private HLE command profile additionally selects `libgcm_sys.sprx:hle`
before native process entry. Actual GCM initialization creates the native IRQ;
its command queue uses a retained producer capability and real LV2/Core waits.
Callback completion requires native fast-call return, successful native sleep
and a reset empty command wait. Guest counters alone do not establish it.
Two fresh processes agree at all four complete checkpoints with binary SHA256
`3d930610c362450dd93b6c11b6812d19622e19f5f27a55e89e1d4e497867aa29`.
Three callbacks complete with argument 1; all eight semantic traces have empty
errors. Seven invalid command lists, duplicate, stale, foreign and wrong-target
producer probes preserve the native queue and counter. A real callback sleeping
in guest time makes the next VBlank reject before posting: native count 1,
posted 1, completed 0 and queue size 1. The same binary passes the six original
clock regressions with HLE and observation disabled. The 182-input receipt and
nine caller override records are retained at
`evidence/continuation-linux/rpcs3-native-hle-final-receipt.json` and
`rpcs3-native-hle-final-source/manifest.json` in the surrounding workspace.
This profile requires an empty graphics FIFO and no flip handler. Active FIFO,
busy-callback delivery, graphics/menu, full witnesses and replay remain open.

The separate packet profile builds with `--rsx-turns --hle-vblank --static-profile`
and opts in with `EMUCAP_RPCS3_RSX_TURNS=development-packet-v1`. Two fresh Null
processes agree at all four complete checkpoints with binary SHA256
`19f1847b393e959790187389031f912fd5e92b078408694988d9dd73d3a0ad9e`.
A real imported GCM context consumes its 1024-word NOP prefix and one Guest
SET_REFERENCE packet: REF is `0x13579bdf`, raw/internal GET equals PUT `0x1008`,
no arguments remain, and the actual RSX owner returns to an idle parked turn.
The typed FIFO reader captures only the completed native cache prefix under
the actual Core event; aborted fills reject. Eight trace errors are empty and
both processes stop normally. The 193-input/97-object provenance and strict
receipt are preserved under `rpcs3-rsx-native-source-2/manifest.json` and
`rpcs3-rsx-reference-real2-receipt.json` in the workspace evidence directory.
This profile requires a single RSX owner, atomic FIFO fetch and zero driver
wake delay. An unresolved label rejects before the native host wait. General
GPU waits, flip handlers, complete GPU/device witnesses and replay remain open.

The same binary also renders the Helengine menu with Vulkan. Two fresh processes
agree on every returned state field and PNG at entry and frames 1, 2 and 60;
three frozen replies and images remain identical at each checkpoint. Frames 2
and 60 visibly contain the complete menu. The RAM observer reads every byte of
all 67964 allocated VM pages without masks, and the CPU observer covers all three
architectural CPUs after boot; their reported values are 64-bit FNV observations,
not raw byte witnesses. Both runs stop normally and all eight trace errors are
empty. The diagnostic receipt is `rpcs3-rsx-menu-observe-real2-receipt.json` in the
workspace evidence directory. Complete GPU/device admission, state restore and
replay remain unproven; the observed menu does not enable those capabilities.

Two further fresh processes repeat six frame-timed MCP taps: down, cross,
circle, down, cross, circle. All nine returned state objects and PNGs agree,
three frozen replies/images remain stable at each point, all 30 trace errors
are empty, and both processes stop normally at frame 34. Visual checks confirm
selection changes, submenu entry and return. The input receipt is
`rpcs3-rsx-menu-input-two-fresh-parent.json` in the workspace evidence directory.
These observations do not establish all pad writer leases or full state/replay.

The optional FXO lifecycle build adds `--fxo-lifetime` and opts in with
`EMUCAP_RPCS3_FXO_LIFETIME=development-root-v1`. Versioned outer calls retain
operation ownership through argument construction and destruction. Observation
retains a physical reader before its first FXO access and checks it around
the frozen verifier through final publication. Teardown revokes admission
before aborts and semi-destructors; contended operations reject before mutation.
Two fresh Null SET_REFERENCE processes agree at all four complete checkpoint
objects, including every field from the earlier packet proof, with binary
SHA256 `17033ed418624d731dd4dcf0c75c1f165ea385a8686ccc84d84d31e2c0dc38ce`.
Both stop normally and all eight trace errors are empty. The 206-input,
116-object provenance and receipt are preserved under
`rpcs3-fxo-native-source-4/manifest.json` and
`rpcs3-fxo-reference-real2-receipt.json` in the workspace evidence directory.
The recipe enrolls 72 direct lifecycle sites; header emitters, aliases and
callback closure are not yet certified. Complete hook coverage, global payload
writer exclusion and canonical Root admission remain false. These lifecycle
results do not provide the missing kernel/device replay witnesses.

The next native integration recognizes the two colliding `logged_t` entries by
their exact native descriptor and destructor, under the same local FXO reader
and IDM lock as the inventory. Receipts bind the actual generation and capture
serial; changed provenance, including a mode downgrade inside a verifier,
rejects before publication. The whole loader and shared-memory initialization
bodies additionally retain the versioned operation frame across callbacks and
local destruction. That frame is present in the linked native executable.
Two fresh Null SET_REFERENCE runs agree on all four complete checkpoint objects
with binary SHA256
`fd0967c6cb793c16713a67e11571f2dea49f7ccc170b39ea59a04b6a3afce170`.
All eight trace errors are empty; each Root diagnostic retains 196 entries and
14 individual typed receipts, including the two distinct diagnostic identities.
The 216-input/118-object manifest is
`rpcs3-root-identity-native-source-1/manifest.json` and the run receipt is
`rpcs3-root-identity-real2-receipt.json` in the workspace evidence directory.

The new binary has a different Guest HLE layout from the earlier lifecycle
binary: linking the defining `cellNetCtl` object moves its 27 registrations
before GCM, shifting affected function addresses by `27 * 8` bytes. Complete
checkpoint objects and RAM/CPU observations differ across those builds; no
fields are masked or removed. The observed registration/import mechanism
explains the address shift, without proving bytewise equivalence of all RAM or
general functional equivalence. Canonical Root admission, complete writer
coverage, kernel/device witnesses and public state support remain unavailable.

The lifecycle producer now captures individual `save_lv2_tag` and
`default_sys_fs_container` values under the retained FXO/IDM/Core cut. It reads
both save flags and all three container fields, using the actual native mutex
and pinned container references. The complete out-of-line PPU serializer entry
also retains the operation frame before its first effects. Raw SPU stays
unsupported because its pre-IDM counter/slot writers need a retained class
lease; zero current values do not supply that proof.
Two fresh Null SET_REFERENCE processes agree on all four complete checkpoint
objects, also equal to the preceding identity build, with binary SHA256
`4ae2540a5623ab7af28d443ae3104a48d85b1dcb9371cf582013e84dd0560cb8`.
All eight trace errors are empty. Each Root diagnostic retains 196 entries and
16 typed receipts, with the actual per-family values recorded separately.
The 230-input/121-object provenance is
`rpcs3-lifecycle-native-source-1/manifest.json`; parent verification includes
`rpcs3-lifecycle-native-parent-baseline-verification.json` and
`rpcs3-lifecycle-native-parent-values-verification.json` in the workspace evidence
directory. These two field projections do not complete the kernel domain or
enable canonical Root admission, global writer coverage or public state support.

The private input sources have an opt-in `--private-input` bootstrap. Their owned Pad
projection preserves metadata, seven actual pad backings, data/history, controls,
Move/gyro fields and configuration-related state without normalization. It
passes 210 portable projection checks; its capture entry still rejects because
the sys_io continuation and retained MCP transaction are unresolved.

The private factory connects port 0, leaves six ports disconnected and establishes
analog neutral values and offsets before publication. The regression executes
real Native Pad/Move constructors, the actual factory and the byte-exact Native
get-data body: the earlier source returns zero axes; the corrected source passes
106 checks with neutral axes of 128. Birth/writer checks pass 39 cases. The worker
returns through the real named-thread entry rather than draining opaque tasks.
Those factory tests do not execute emulator bootstrap or sys_io services. The
subsequent Native bootstrap applies generation-owned configuration before the
final Load backup and static seal, binds the actual creator before publication,
and joins the finished worker before processing Qt events. Disabled gyro events
retain their original no-op return; enabled writer entry points still reject
before their first effects.

The frozen launch policy supplies `RPCS3-EMUCAP` and a fixed nonzero 16-byte PSID
before Native configuration loading. These Guest-visible fields were previously
random across launches; they are not removed from the comparison. The actual
Native nickname and open-PSID getters return the configured values. Two fresh
menu runs using binary SHA256
`5ecc316b03b7a840ca32bf16122989c93ae49574de7a60b9289f0240bdf69016`
agree on complete Native config/input bytes, all five birth receipts, every
returned state field at nine checkpoints and 48 physical PNGs, with six taps and
normal stops in both runs. Image file paths are validated separately as host
metadata. RAM/CPU observations remain 64-bit FNV observations, not raw complete
state witnesses.

Provenance preserves eight source inputs, 876 generated headers, 131 object
metadata records and the executable. Source/test hashes and evidence are in
`rpcs3-private-input-final-handoff.json`; independent comparisons are
`rpcs3-private-input-identity-parent-{menu,birth}-comparison.json` in the workspace
evidence directory. Input admission, complete writer coverage, the sys_io
continuation/Guest-delay ledger, retained MCP transaction and full kernel/device
replay witnesses remain unavailable. Public state support stays disabled.

Each completed opcode is charged once. Terminal native unwind proceeds before
actor retirement, and native workers deliver logical device events under an
actual delegated lease. VBlank preflight retains context, IDM and queue locks
through native posting. An exact worker-local capability lends those locks to
the normal native send path; the ordinary path retains its normal locking.
Full queues reject before native counters or driver timestamps change.

Validation from the surrounding `helworks-emu` Docker workspace:

- Six fresh processes agree in pairs for CPU, timer and VBlank fixtures, with
  binary SHA256 `8510efbd13e0390091a5cdddf29e09dcddfac6d58f07e6789da31cbfade467e5`.
- A real raw RSX queue reaches 32 entries; the 33rd post rejects with native
  count, driver count and queue size still 32. Capability mismatch, stale,
  foreign-thread and duplicate-send probes also pass.
- The source receipt records 59 exact inputs. Evidence lives at
  `evidence/continuation-linux/rpcs3-native-queue-final6-receipt.json`,
  `rpcs3-native-queue-final6-source/manifest.json` and
  `rpcs3-vblank-saturation-1/` in that workspace.

`check-native.py` uses cached compiler settings and immutable native archives,
writing isolated overrides instead of rebuilding the shared SDK. Fixture ELF
sources, Docker runner, MCP client and firmware are supplied by the surrounding
workspace. Run builds and fixtures inside that Docker runner, with direct
Xvfb, shared memory and private writable HOME/configuration. Host elapsed time
never selects a guest result.

The observation aggregator explicitly reports partial coverage and unsupported
objects. Typed helper tests and these clock proofs do not close full FXO/device
admission. Private replay ownership code prepares that later integration; it
does not certify complete replay. New profiles and helper integrations require
their own source/binary receipts and runtime proof.
