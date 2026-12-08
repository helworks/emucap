#[path = "debug_input.rs"]
pub(crate) mod input;

use std::sync::Arc;

use rmcp::handler::server::wrapper::Parameters;
use rmcp::model::CallToolResult;
use rmcp::service::{RequestContext, RoleServer};
use serde_json::{Map, Value};

use emucap::live::tools::ToolOutput;

use crate::args::{
    BreakOnResetArgs, EmptyArgs, ExecutionSpeedArgs, FindPatternArgs, GetTraceArgs, PathArgs,
    ProbeArgs, RecordWindowArgs, ResolveTileArgs, RoutedOperationArgs, SetLayerEnableArgs,
    SetTraceArgs, TimelineAdvanceArgs, TimelineSeekArgs, TimelineStartArgs, WatchRegisterArgs,
};
use crate::{
    analysis_surface, invalid_request_result, recording, timeline_surface, tool_output_result,
    Emucap,
};

const OPERATIONS: &[&str] = &[
    "execution_speed",
    "set_input",
    "read_input_polls",
    "hold_touch",
    "release_touch",
    "pulse_touch_while_running",
    "pulse_while_running",
    "hold_until",
    "dismiss_failure",
    "find_pattern",
    "dump_memory",
    "probe",
    "power_cycle",
    "get_video_state",
    "resolve_tile",
    "set_layer_enable",
    "record_window",
    "watch_register",
    "set_trace",
    "get_trace",
    "break_on_reset",
    "timeline_start",
    "timeline_advance",
    "timeline_seek",
    "timeline_end",
];

#[cfg(test)]
pub(crate) fn operation_ids() -> &'static [&'static str] {
    OPERATIONS
}

pub(crate) fn supports(operation: &str) -> bool {
    OPERATIONS.contains(&operation)
}

pub(crate) fn advertised(status: &Value, operation: &str) -> bool {
    status.pointer("/contracts/state").and_then(Value::as_str) == Some("validated")
        && status
            .get("methods")
            .and_then(Value::as_array)
            .is_some_and(|methods| methods.iter().any(|method| method == operation))
}

fn add<T: schemars::JsonSchema>(
    operations: &mut Map<String, Value>,
    status: &Value,
    id: &str,
    description: &str,
) {
    if advertised(status, id) {
        operations.insert(
            id.into(),
            serde_json::json!({
                "description": description,
                "arguments_schema": schemars::schema_for!(T),
            }),
        );
    }
}

pub(crate) fn describe(status: &Value) -> Value {
    let mut operations = Map::new();
    input::describe(status, &mut operations);
    add::<ExecutionSpeedArgs>(&mut operations, status, "execution_speed",
        "Query host pacing with {}. Set limited with an advertised percent (100=normal, 50=half, 200=double), or unlimited with mode only. Check the returned effective policy and execution state. Rates and limits are in status.execution_speed_capability.");
    add::<EmptyArgs>(
        &mut operations,
        status,
        "dismiss_failure",
        "Dismiss preserved failure evidence only after it has been inspected.",
    );
    add::<FindPatternArgs>(
        &mut operations,
        status,
        "find_pattern",
        "Search an advertised memory region without transferring it in full.",
    );
    add::<PathArgs>(
        &mut operations,
        status,
        "dump_memory",
        "Write the backend's standard memory dump set to a new local directory.",
    );
    add::<ProbeArgs>(
        &mut operations,
        status,
        "probe",
        "Atomically restore, advance, and read one memory value; return frozen.",
    );
    add::<EmptyArgs>(
        &mut operations,
        status,
        "power_cycle",
        "Invoke the runtime's native full-reload boundary and return only after the same launch generation and content selection reconnect. This does not prove that battery data reached storage.",
    );
    add::<EmptyArgs>(
        &mut operations,
        status,
        "get_video_state",
        "Read device-specific decoded video state.",
    );
    add::<ResolveTileArgs>(
        &mut operations,
        status,
        "resolve_tile",
        "Resolve an advertised video coordinate to backing character data.",
    );
    add::<SetLayerEnableArgs>(
        &mut operations,
        status,
        "set_layer_enable",
        "Read or change the persistent video-layer mask.",
    );
    add::<RecordWindowArgs>(
        &mut operations,
        status,
        "record_window",
        "Capture a bounded guest-time window and return frozen. Use advertised events, limits and callback scopes; omitted options keep producer defaults. For state_load, first save_state(preserve_for_recording=true), then pass its frame-boundary snapshot_id and the required dense movie; this operation owns restoration. Interpret evidence within the selected scope: integrity=complete supports complete-window claims, other integrity states support partial evidence.",
    );
    add::<WatchRegisterArgs>(
        &mut operations,
        status,
        "watch_register",
        "Arm a bounded persistent register-range watch.",
    );
    add::<SetTraceArgs>(
        &mut operations,
        status,
        "set_trace",
        "Enable or disable the backend's persistent execution trace.",
    );
    add::<GetTraceArgs>(
        &mut operations,
        status,
        "get_trace",
        "Read a bounded recent execution trace.",
    );
    add::<BreakOnResetArgs>(
        &mut operations,
        status,
        "break_on_reset",
        "Arm or disarm persistent reset-handler observation.",
    );

    add::<TimelineStartArgs>(
        &mut operations,
        status,
        "timeline_start",
        "Start a timeline at the current frozen state (timeline frame 0). Frames are counted by emucap from here, not by the emulator. A checkpoint (save_state plus a registers and full-memory digest) is kept every checkpoint_interval frames in the generation's session folder; starting again replaces the previous timeline.",
    );
    add::<TimelineAdvanceArgs>(
        &mut operations,
        status,
        "timeline_advance",
        "Record frames from the end of the timeline: apply each recorded input, step one frame, keep a register witness per frame and a checkpoint at every interval. Requires the guest frozen where the timeline left it at the recording end. Returns frozen with the frame reached and its digest.",
    );
    add::<TimelineSeekArgs>(
        &mut operations,
        status,
        "timeline_seek",
        "Bring the frozen guest to a recorded timeline frame, backward or forward: load the nearest checkpoint at or before it and re-run the recorded inputs frame by frame. Every recorded witness passed is compared; a mismatch fails with timeline_divergence and the frame. Out-of-range or not-frozen requests are rejected without touching the guest. Returns frozen with the digest, checkpoint used, frames re-run and the adapter's load reply.",
    );
    add::<EmptyArgs>(
        &mut operations,
        status,
        "timeline_end",
        "End the timeline and remove its checkpoints and recorded inputs from the session folder.",
    );

    let available = status.pointer("/contracts/state").and_then(Value::as_str) == Some("validated");
    let next_action = if available {
        serde_json::json!({
            "tool": "debug",
            "arguments": {
                "operation": "Select one key from operations.",
                "known_capability_revision": "Reuse capability_revision from this response.",
                "arguments": "Use the selected arguments_schema exactly."
            }
        })
    } else {
        serde_json::json!({
            "tool": "status",
            "arguments": {},
            "reason": "No validated live capability snapshot is cached."
        })
    };

    serde_json::json!({
        "surface": "debug",
        "available": available,
        "capability_revision": status.get("capability_revision"),
        "input_buttons": status.get("input_buttons"),
        "input_axes": status.get("input_axes"),
        "operations": operations,
        "next_action": next_action
    })
}

pub(crate) async fn execute(
    server: &Emucap,
    arguments: RoutedOperationArgs,
    context: RequestContext<RoleServer>,
) -> CallToolResult {
    if arguments.operation == "describe" {
        if arguments
            .arguments
            .as_ref()
            .is_some_and(|values| !values.is_empty())
            || arguments.known_capability_revision.is_some()
        {
            return invalid_request_result(
                "debug operation=describe accepts no arguments or capability revision",
            );
        }
        return tool_output_result(ToolOutput::Json(describe(
            &server.surface_description_status(),
        )));
    }

    if arguments.operation == "execution_speed" {
        return execute_speed(server, arguments);
    }

    let status = match server.current_surface_status() {
        Ok(status) => status,
        Err(error) => return error,
    };
    if let Err(error) = server.validate_routed_operation(
        &status,
        "debug",
        &arguments.operation,
        arguments.known_capability_revision.as_deref(),
        supports(&arguments.operation),
        advertised(&status, &arguments.operation),
    ) {
        return error;
    }
    let operation = arguments.operation;
    match operation.as_str() {
        "read_input_polls"
        | "set_input"
        | "hold_touch"
        | "release_touch"
        | "pulse_touch_while_running"
        | "pulse_while_running"
        | "hold_until" => input::execute(server, &status, &operation, arguments.arguments).await,
        "dismiss_failure" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.dismiss_failure(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        "find_pattern" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.find_pattern(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        "dump_memory" => match analysis_surface::parse_arguments(&operation, arguments.arguments) {
            Ok(values) => server.dump_memory(Parameters(values)).await,
            Err(error) => invalid_request_result(error),
        },
        "probe" => match analysis_surface::parse_arguments(&operation, arguments.arguments) {
            Ok(values) => server.probe(Parameters(values)).await,
            Err(error) => invalid_request_result(error),
        },
        "power_cycle" => match analysis_surface::parse_arguments(&operation, arguments.arguments) {
            Ok(values) => server.power_cycle(Parameters(values)).await,
            Err(error) => invalid_request_result(error),
        },
        "get_video_state" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.get_video_state(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        "resolve_tile" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.resolve_tile(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        "set_layer_enable" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.set_layer_enable(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        "record_window" => match analysis_surface::parse_arguments(&operation, arguments.arguments)
        {
            Ok(values) => {
                recording::run_record_window(Arc::clone(&server.link), values, context).await
            }
            Err(error) => invalid_request_result(error),
        },
        "watch_register" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.watch_register(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        "set_trace" => match analysis_surface::parse_arguments(&operation, arguments.arguments) {
            Ok(values) => server.set_trace(Parameters(values)).await,
            Err(error) => invalid_request_result(error),
        },
        "get_trace" => match analysis_surface::parse_arguments(&operation, arguments.arguments) {
            Ok(values) => server.get_trace(Parameters(values)).await,
            Err(error) => invalid_request_result(error),
        },
        "break_on_reset" => {
            match analysis_surface::parse_arguments(&operation, arguments.arguments) {
                Ok(values) => server.break_on_reset(Parameters(values)).await,
                Err(error) => invalid_request_result(error),
            }
        }
        timeline_surface::START
        | timeline_surface::ADVANCE
        | timeline_surface::SEEK
        | timeline_surface::END => {
            timeline_surface::execute(server, &operation, arguments.arguments)
        }
        _ => invalid_request_result(format!(
            "unknown debug operation: {operation}; call operation=describe"
        )),
    }
}

// Admission, capability validation and mutation share one nonblocking lease acquisition.
pub(crate) fn execute_speed(server: &Emucap, arguments: RoutedOperationArgs) -> CallToolResult {
    let mut link = match server.link.try_lock() {
        Ok(link) => link,
        Err(std::sync::TryLockError::Poisoned(error)) => error.into_inner(),
        Err(std::sync::TryLockError::WouldBlock) => return emucap::mcp_result::error_result(
            "busy", "active_operation: finish or cancel the active Control operation before changing pacing"),
    };
    let status = match server.surface_status_with_link(&mut *link) {
        Ok(status) => status,
        Err(error) => return error,
    };
    if let Err(error) = server.validate_routed_operation(
        &status,
        "debug",
        "execution_speed",
        arguments.known_capability_revision.as_deref(),
        true,
        advertised(&status, "execution_speed"),
    ) {
        return error;
    }
    match analysis_surface::parse_arguments("execution_speed", arguments.arguments) {
        Ok(values) => crate::observation_speed::execution_speed_locked(&mut *link, values),
        Err(error) => invalid_request_result(error),
    }
}
