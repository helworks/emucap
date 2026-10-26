//! Cemu (Wii U) producer: `emucap-cemu-host` from `adapters/cemu/build.sh`.
//!
//! The host wrapper seeds a generation-owned Cemu profile (OpenGL, a GamePad controller profile)
//! and runs the emucap-patched Cemu, whose OpenGL renderer offers a frame boundary at each TV
//! buffer swap. The wrapper runs Cemu in its deterministic mode (single-core interpreter,
//! instruction-counted guest time, GPU and IOSU in lockstep with the CPU), which makes a frozen
//! stop an emulator-wide pause and parks a controlled start before the first guest instruction.

use super::producer::ProducerAdapter;

pub const ADAPTER: ProducerAdapter = ProducerAdapter {
    adapter: "cemu",
    console: "Wii U",
    binary_env: "EMUCAP_CEMU_BIN",
    binary_name: "emucap-cemu-host",
    build_outputs: &["adapters/cemu/work/build"],
    content_extensions: &["wuhb", "rpx", "wua", "wud", "wux"],
    accepts_directory: false,
    content_flag: "--rom",
    build_script: "adapters/cemu/build.sh",
    controlled_start: true,
};

#[cfg(test)]
#[path = "cemu_tests.rs"]
mod tests;
