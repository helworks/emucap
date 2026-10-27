# Private native RPCS3 development

These sources develop logical CPU scheduling and native observation against
RPCS3 pin `2d103407f8715a4feff64012bd2d195878965822`. Public state support remains
disabled. Complete PS3 witnesses, restore/replay and the Helengine menu are
still open work.

The validated clock profile uses static PPU decoding, the Null renderer and
an empty RSX FIFO. It covers real PPU thread creation/atomics/sleep/join, native
one-shot/periodic timers and raw-context VBlank events. HLE VBlank, active FIFO
ordering, SPU execution and other renderers are not approved by these proofs.
The clock proof retains the original SPU LLVM/precompilation configuration;
it is not evidence for a future profile with different settings.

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
