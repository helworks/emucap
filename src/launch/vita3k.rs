//! Vita3K (PlayStation Vita) producer: `emucap-vita3k-host` from `adapters/vita3k/build.sh`.
//!
//! The host wrapper installs the `.vpk` into a generation-owned copy of the operator's Vita
//! preference tree (`EMUCAP_VITA3K_PREF`) and runs the emucap-patched Vita3K SDL frontend, which
//! serves the control wire from inside the emulator. The default managed profile uses a
//! cooperative guest scheduler and virtual vblanks. Controlled startup parks before library
//! module-start callbacks and guest entry; the first resume or step releases that boundary.

use super::producer::ProducerAdapter;

pub const ADAPTER: ProducerAdapter = ProducerAdapter {
    adapter: "vita3k",
    console: "PlayStation Vita",
    binary_env: "EMUCAP_VITA3K_BIN",
    binary_name: "emucap-vita3k-host",
    build_outputs: &["adapters/vita3k/work/build"],
    content_extensions: &["vpk"],
    accepts_directory: false,
    content_flag: "--rom",
    build_script: "adapters/vita3k/build.sh",
    controlled_start: true,
};

#[cfg(test)]
#[path = "vita3k_tests.rs"]
mod tests;
