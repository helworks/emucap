use std::time::Duration;

use emucap::live::link::{EmulatorLink, LinkError};
use emucap::live::runtime::{ProcessState, RuntimeStore};
use emucap::live::tools::{self, ToolOutput};

use crate::args::ReattachArgs;

/// Reattach the exact generation and wait until its adapter reconnects. There is no host-time
/// limit: the wait ends when the adapter identifies the generation, on a link error, when the
/// generation's emulator process has exited, or when the request is cancelled.
pub(crate) fn make_reattach(
    link: &mut (dyn EmulatorLink + Send),
    args: &ReattachArgs,
    cancelled: &dyn Fn() -> bool,
) -> serde_json::Value {
    let prepared = match link.reattach_runtime(&args.launch_id) {
        Ok(prepared) => prepared,
        Err(error) => {
            return serde_json::json!({
                "reattached": false,
                "launch_id": args.launch_id,
                "reason": error.to_string(),
                "error_kind": error.kind(),
                "next_action": "Inspect runtime ownership and retry only after the former lease is returned.",
            })
        }
    };
    let store = RuntimeStore::discover().ok();
    let mut last_error: Option<String> = None;
    loop {
        match tools::status(link) {
            Ok(ToolOutput::Json(status))
                if link.capabilities().identity.launch_id.as_deref()
                    == Some(args.launch_id.as_str()) =>
            {
                return serde_json::json!({
                    "reattached": true,
                    "launch_id": args.launch_id,
                    "listener": prepared,
                    "status": status,
                });
            }
            Ok(_) => {
                last_error =
                    Some("adapter status did not identify the requested generation".into());
            }
            Err(LinkError::NotConnected | LinkError::Timeout) => {
                last_error = Some("adapter has not reconnected yet".into());
            }
            Err(error) => {
                return serde_json::json!({
                    "reattached": false,
                    "launch_id": args.launch_id,
                    "listener": prepared,
                    "reason": error.to_string(),
                    "error_kind": error.kind(),
                    "next_action": "Inspect status; do not replace or edit runtime files until the exact generation identity is resolved.",
                })
            }
        }
        let exited = store
            .as_ref()
            .zip(link.endpoint_port())
            .and_then(|(store, port)| store.read_current(port).ok().flatten())
            .is_some_and(|current| {
                current.launch_id == args.launch_id
                    && current.process_state() == ProcessState::Exited
            });
        if exited || cancelled() {
            let reason = if exited {
                "the generation's emulator process exited before its adapter reconnected".into()
            } else {
                format!(
                    "the reattach request was cancelled: {}",
                    last_error.unwrap_or_else(|| "adapter has not reconnected yet".into())
                )
            };
            return serde_json::json!({
                "reattached": false,
                "launch_id": args.launch_id,
                "listener": prepared,
                "reason": reason,
                "next_action": "Call status again. The listener and returned lease remain bound to this exact generation; do not launch a duplicate.",
            });
        }
        std::thread::sleep(Duration::from_millis(50));
    }
}

#[cfg(test)]
#[path = "reattach_tests.rs"]
mod tests;
