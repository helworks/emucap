//! Xenia Canary (Xbox 360) producer: `emucap-xenia-host` from `adapters/xenia/build.sh`.
//!
//! The host wrapper runs the emucap-patched Xenia Canary (Vulkan renderer, nop audio and input
//! backends) with its storage, content and cache roots inside the launch generation, in its
//! deterministic mode: emulated guest time, a command processor that the kicking guest thread
//! waits for, and a controlled start that parks the main thread before its first instruction. The
//! producer offers a frame boundary after every guest swap on the command processor thread. Its
//! experimental savestates need a stack walker the POSIX build does not implement, so there are
//! no savestates.

use super::producer::ProducerAdapter;

pub const ADAPTER: ProducerAdapter = ProducerAdapter {
    adapter: "xenia",
    console: "Xbox 360",
    binary_env: "EMUCAP_XENIA_BIN",
    binary_name: "emucap-xenia-host",
    build_outputs: &["adapters/xenia/work/build"],
    content_extensions: &["xex", "iso"],
    accepts_directory: false,
    content_flag: "--rom",
    build_script: "adapters/xenia/build.sh",
    controlled_start: true,
};

#[cfg(test)]
#[path = "xenia_tests.rs"]
mod tests;
