# emucap: Azahar (Nintendo 3DS) producer

`emucap-azahar-host` is a headless libretro frontend for the pinned Azahar libretro core
(`upstream.lock`, Azahar 2125.1.1). It runs the software renderer, needs no display or GPU, and
serves emucap's control wire from inside its own process through `adapters/_common/emucap_producer`.
One `retro_run()` is one emulated frame; requests run between frames on the emulator thread.

## Build

```bash
adapters/azahar/build.sh             # EMUCAP_AZAHAR_SRC=<recursive checkout> reuses local objects
```

The script checks out the pinned commit with its submodules into `adapters/azahar/work/azahar`,
applies `patches/`, builds `azahar_libretro.so` (`ENABLE_LIBRETRO=ON`, OpenGL and Vulkan off), then
builds `work/build/emucap-azahar-host` and copies the core beside it. The host loads the core from
its own directory, `--core`, or `EMUCAP_AZAHAR_CORE`. `EMUCAP_AZAHAR_BIN` pins another host.

Patches (applied to the work tree only):

- `0001-emucap-fixed-clock-and-ticks.patch`: when `EMUCAP_FIXED_TIME` is set (the host sets it,
  default 946681277), the core boots from that RTC value and a fixed CPU tick origin instead of
  host time and a random tick offset.
- `0002-emucap-debug-exports.patch`: C exports (`emucap_fcram_*`, `emucap_read_vaddr`,
  `emucap_cpu_*`) that the host resolves with `dlsym` for physical FCRAM, process virtual memory
  and ARM11 registers. The libretro memory map alone only publishes VMAs that exist at load time.
- `0003-emucap-deterministic-mode.patch`: when `EMUCAP_DETERMINISTIC` is set (the host sets it),
  async HLE operations (file reads and opens, AM scans) run on the emulation thread and wake the
  guest after their emulated delay only (Azahar's `deterministic_async_operations`; the FS read and
  open delays no longer subtract measured host time); console unique data, the MAC address and
  ECC/RSA nonces come from fixed-seed AES-OFB generators instead of the host entropy pool; the
  emulator host-tick SVC reports emulated time; and the savestate drain of pending async work is
  bounded by emulated loop iterations instead of 5 s of host time.
- `0004-emucap-sw-framebuffer-address-init.patch`: the software renderer's framebuffer starts with
  color and depth address 0. A state load or reset recreates the GPU, and the new framebuffer
  could reuse the old one's memory with its last addresses, so `Bind()` never fetched the buffer
  pointers and the first depth write after a load from before the 3D scene crashed (SIGSEGV in
  `SwRenderer::Framebuffer::SetDepth`).

## Machine files

None for homebrew (`.3dsx`) and decrypted titles. Encrypted titles need the operator's AES keys in
the generation's `Azahar/sysdata`; none are distributed. The core's user directory is
`./Azahar` under the launch generation (the host's working directory), including the virtual SD
card the title writes to.

## Behaviour

- `step` counts frames; instruction steps and breakpoints are not offered.
- `launch(start_frozen: true)` parks before the first `retro_run()`.
- Buttons: `a b x y l r zl zr start select up down left right`, port 0. HOME (L3 in the core) is
  not offered because the libretro core also uses it to toggle the screen layout. `pointer`
  `{x, y, down}` in screenshot coordinates drives the touch screen.
- `screenshot` is the core's default stacked layout (400x480: top screen above the bottom screen).
- Optional `EMUCAP_FRAME_STREAM=<file or FIFO>` appends every presented frame (same layout, RGB24) with a 56-byte header (`EFS1`, size, format, guest frame, monotonic/realtime ns, drop count); a bounded queue drops frames rather than block the emulator. Unset: no effect.
- Memory: `fcram` (physical FCRAM, offset-based, batch-readable), `vaddr` (current process
  virtual space, read-only, unmapped bytes fail the read), `vram` (from the libretro memory map;
  reads go through the live process view, writes use the published map and fail after the first
  `load_state` or `reset`, because the core rebuilds its memory without republishing the map).
- `get_state` reports ARM11 `cpu.r0`..`cpu.r14`, `cpu.pc`, `cpu.cpsr` per core (`arm11` is the
  application core).
- Savestates are the core's `retro_serialize` payload plus the held buttons. Serialization drains
  pending HLE async operations first (the core runs its loop for that), so a save can advance
  emulated time slightly when async work is pending.
- Determinism: with patches 0001 and 0003 nothing in a managed generation reads host time, host
  entropy or host thread timing, so a `start_frozen` cold boot is identical across launches
  (screens, registers, full FCRAM) and replays from a savestate match the live run. The host also
  pins `TZ=UTC` because the shared-page clock converts through `mktime`.

## License

GPL-2.0-or-later (Azahar is GPLv2+).
