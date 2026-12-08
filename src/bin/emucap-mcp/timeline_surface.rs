//! Debug-surface operations for the server-composed timeline (`execution.timeline-seek`).
//!
//! One timeline per Control server, bound to the launch generation it started in. Its
//! checkpoints and recorded movie live in that generation's session folder and are removed by
//! timeline_end, by a replacing timeline_start, by a generation change, and by stop.

use std::path::PathBuf;

use emucap::live::link::{EmulatorLink, LinkError};
use emucap::live::runtime::RuntimeStore;
use emucap::live::timeline::{self, InputRow, Timeline};
use emucap::live::tools::ToolOutput;
use emucap::mcp_result::{error_result, link_error_result};
use rmcp::model::CallToolResult;
use serde_json::{Map, Value};

use crate::args::{EmptyArgs, TimelineAdvanceArgs, TimelineSeekArgs, TimelineStartArgs};
use crate::{analysis_surface, invalid_request_result, tool_output_result, Emucap};

pub(crate) const START: &str = "timeline_start";
pub(crate) const ADVANCE: &str = "timeline_advance";
pub(crate) const SEEK: &str = "timeline_seek";
pub(crate) const END: &str = "timeline_end";

fn reply(value: Result<Value, LinkError>) -> CallToolResult {
    match value {
        Ok(value) if value.get("status").and_then(Value::as_str) == Some("failed") => {
            CallToolResult::structured_error(value)
        }
        Ok(value) => tool_output_result(ToolOutput::Json(value)),
        Err(error) => link_error_result(error),
    }
}

/// The generation's session folder: `<runtime sessions>/<port>/generations/<launch_id>/timeline`.
fn session_dir(link: &dyn EmulatorLink) -> Result<PathBuf, LinkError> {
    let port = link.endpoint_port();
    let launch_id = link.capabilities().identity.launch_id.clone();
    let (Some(port), Some(launch_id)) = (port, launch_id) else {
        return Err(LinkError::Emulator {
            kind: "unsupported".into(),
            message: "timeline requires a managed runtime generation (its checkpoints live in the generation's session folder)".into(),
        });
    };
    let store = RuntimeStore::discover().map_err(|error| LinkError::Protocol(error.to_string()))?;
    Ok(store.generation_dir(port, &launch_id).join("timeline"))
}

pub(crate) fn rows(args: TimelineAdvanceArgs) -> Result<Vec<InputRow>, String> {
    match (args.movie, args.frames) {
        (Some(movie), None) => {
            if !args.buttons.is_empty() {
                return Err(
                    "buttons applies only to a frames advance; put inputs in the movie".into(),
                );
            }
            timeline::rows_from_movie(&movie)
        }
        (None, Some(frames)) => {
            if frames == 0 || frames > timeline::MAX_ADVANCE_FRAMES {
                return Err(format!(
                    "frames must be 1..={}",
                    timeline::MAX_ADVANCE_FRAMES
                ));
            }
            let buttons: Vec<String> = args
                .buttons
                .iter()
                .map(|button| button.trim().to_ascii_lowercase())
                .collect();
            Ok((0..frames)
                .map(|_| InputRow {
                    buttons: buttons.clone(),
                    axes: Default::default(),
                })
                .collect())
        }
        _ => Err("give exactly one of movie or frames".into()),
    }
}

/// End the timeline, if any, and return its cleanup summary.
pub(crate) fn end_current(server: &Emucap) -> Option<Value> {
    let mut slot = server.timeline.lock().unwrap_or_else(|e| e.into_inner());
    slot.take().map(Timeline::end)
}

pub(crate) fn execute(
    server: &Emucap,
    operation: &str,
    arguments: Option<Map<String, Value>>,
) -> CallToolResult {
    match operation {
        START => match analysis_surface::parse_arguments::<TimelineStartArgs>(operation, arguments)
        {
            Ok(args) => start(server, args),
            Err(error) => invalid_request_result(error),
        },
        ADVANCE => {
            match analysis_surface::parse_arguments::<TimelineAdvanceArgs>(operation, arguments)
                .and_then(rows)
            {
                Ok(rows) => with_timeline(server, |timeline, link| timeline.advance(link, rows)),
                Err(error) => invalid_request_result(error),
            }
        }
        SEEK => match analysis_surface::parse_arguments::<TimelineSeekArgs>(operation, arguments) {
            Ok(args) => with_timeline(server, |timeline, link| timeline.seek(link, args.frame)),
            Err(error) => invalid_request_result(error),
        },
        END => match analysis_surface::parse_arguments::<EmptyArgs>(operation, arguments) {
            Ok(_) => match end_current(server) {
                Some(summary) => reply(Ok(summary)),
                None => error_result("bad_state", "no timeline is active; nothing was removed"),
            },
            Err(error) => invalid_request_result(error),
        },
        other => invalid_request_result(format!("unknown timeline operation: {other}")),
    }
}

fn start(server: &Emucap, args: TimelineStartArgs) -> CallToolResult {
    let mut link = server.link();
    let mut slot = server.timeline.lock().unwrap_or_else(|e| e.into_inner());
    let dir = match session_dir(&*link) {
        Ok(dir) => dir,
        Err(error) => return link_error_result(error),
    };
    // Validate what start validates before discarding a previous timeline, so a rejected start
    // leaves an existing timeline intact.
    let missing = timeline::missing_methods(&*link);
    if !missing.is_empty() {
        return error_result(
            "unsupported",
            format!("timeline requires adapter methods {missing:?}"),
        );
    }
    let replaced = slot.take().map(Timeline::end);
    if dir.exists() {
        // A leftover folder from a previous server process for this same generation.
        if let Err(error) = std::fs::remove_dir_all(&dir) {
            return error_result(
                "bad_state",
                format!(
                    "cannot clear the timeline folder {}: {error}",
                    dir.display()
                ),
            );
        }
    }
    match Timeline::start(&mut *link, dir, args.checkpoint_interval) {
        Ok((timeline, mut value)) => {
            *slot = Some(timeline);
            if let (Some(object), Some(replaced)) = (value.as_object_mut(), replaced) {
                object.insert("replaced_timeline".into(), replaced);
            }
            reply(Ok(value))
        }
        Err(error) => link_error_result(error),
    }
}

fn with_timeline(
    server: &Emucap,
    operation: impl FnOnce(&mut Timeline, &mut dyn EmulatorLink) -> Result<Value, LinkError>,
) -> CallToolResult {
    let mut link = server.link();
    let mut slot = server.timeline.lock().unwrap_or_else(|e| e.into_inner());
    let Some(timeline) = slot.as_mut() else {
        return error_result(
            "bad_state",
            "no timeline is active; call debug operation timeline_start on a frozen guest first",
        );
    };
    let live = link.capabilities().identity.launch_id.clone();
    if live.as_deref() != timeline.launch_id() {
        let ended = slot.take().map(Timeline::end);
        return CallToolResult::structured_error(serde_json::json!({
            "status": "failed",
            "error": "bad_state",
            "message": "the timeline belonged to a previous launch generation; it was ended and its checkpoints removed",
            "ended_timeline": ended,
        }));
    }
    reply(operation(timeline, &mut *link))
}

#[cfg(test)]
#[path = "timeline_surface_tests.rs"]
mod tests;
