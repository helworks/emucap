//! Advances end on emulated units, never on host time.
//!
//! Several adapters and native hooks still stop an advance when a host budget runs out and report
//! `{status:"interrupted", reason:"host_deadline", count:k}` with `k < requested`: where the advance
//! stopped then depends on host speed. Every such stop is a frozen unit boundary, so the Control
//! side continues the advance from there for the remaining units until the requested count is
//! reached. The caller sees one completed advance whose length depends only on the request.

use serde_json::Value;

/// Advance methods whose replies carry a unit count.
const ADVANCE_METHODS: [&str; 4] = [
    "step",
    "step_instructions",
    "step_input_polls",
    "run_frames",
];

/// Parameter keys an advance count may use, in lookup order.
const COUNT_KEYS: [&str; 3] = ["frames", "count", "n"];

pub(crate) fn is_advance(method: &str) -> bool {
    ADVANCE_METHODS.contains(&method)
}

fn requested_units(params: &Value) -> Option<(&'static str, u64)> {
    COUNT_KEYS
        .iter()
        .find_map(|key| params.get(*key).and_then(Value::as_u64).map(|n| (*key, n)))
}

fn completed_units(reply: &Value) -> Option<u64> {
    reply
        .get("count")
        .and_then(Value::as_u64)
        .or_else(|| reply.get("completed").and_then(Value::as_u64))
}

/// Whether `reply` is an advance cut short by a host-time budget.
pub(crate) fn stopped_on_host_time(reply: &Value) -> bool {
    reply.get("status").and_then(Value::as_str) == Some("interrupted")
        && reply.get("reason").and_then(Value::as_str) == Some("host_deadline")
}

/// The request that continues an advance after a host-time stop, if one is needed: the same
/// parameters with the count reduced to the units still owed.
pub(crate) fn continuation(params: &Value, reply: &Value) -> Option<Value> {
    if !stopped_on_host_time(reply) {
        return None;
    }
    let (key, requested) = requested_units(params)?;
    let done = completed_units(reply)?;
    if done >= requested {
        return None;
    }
    let mut next = params.clone();
    next[key] = Value::from(requested - done);
    Some(next)
}

/// Fold the replies of one advance and its continuations into the reply of one advance of the
/// originally requested length.
pub(crate) fn merge(original: &Value, first: &Value, last: Value, total: u64) -> Value {
    let mut merged = last;
    if let Some(object) = merged.as_object_mut() {
        if stopped_on_host_time(&Value::Object(object.clone())) {
            // Only reachable when the adapter returned a host-time stop without a usable count.
            return Value::Object(object.clone());
        }
        object.insert("count".into(), Value::from(total));
        if object.contains_key("completed") {
            object.insert("completed".into(), Value::from(total));
        }
        if let Some((_, requested)) = requested_units(original) {
            if object.contains_key("requested") {
                object.insert("requested".into(), Value::from(requested));
            }
        }
        if let Some(before) = first.get("frame_before") {
            object.insert("frame_before".into(), before.clone());
        }
        if let Some(was_running) = first.get("was_running") {
            object.insert("was_running".into(), was_running.clone());
        }
    }
    merged
}

/// Run one advance through `call`, continuing it after every host-time stop until the requested
/// units are done or the adapter stops for any other reason (completion, breakpoint, cancellation,
/// error). `call` receives each request's parameters and whether it is a continuation.
pub(crate) fn advance_to_completion<E>(
    params: Value,
    mut call: impl FnMut(Value, bool) -> Result<Value, E>,
) -> Result<Value, E> {
    let first = call(params.clone(), false)?;
    let Some(mut next) = continuation(&params, &first) else {
        return Ok(first);
    };
    let mut total = completed_units(&first).unwrap_or(0);
    let mut last;
    loop {
        let requested = requested_units(&next).map_or(0, |(_, n)| n);
        last = call(next.clone(), true)?;
        let done = completed_units(&last).unwrap_or(0).min(requested);
        total += done;
        match continuation(&next, &last) {
            Some(more) => next = more,
            None => break,
        }
    }
    Ok(merge(&params, &first, last, total))
}

#[cfg(test)]
#[path = "advance_continuation_tests.rs"]
mod tests;
