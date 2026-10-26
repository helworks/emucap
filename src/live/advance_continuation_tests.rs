use super::*;
use serde_json::json;

/// A fake adapter that runs at most `budget` frames per request before a host-time stop.
struct HostLimited {
    budget: u64,
    frame: u64,
    requests: Vec<(Value, bool)>,
}

impl HostLimited {
    fn call(&mut self, params: Value, continued: bool) -> Result<Value, String> {
        self.requests.push((params.clone(), continued));
        let requested = params["frames"].as_u64().unwrap();
        let before = self.frame;
        let done = requested.min(self.budget);
        self.frame += done;
        let mut reply = json!({
            "status": if done == requested { "completed" } else { "interrupted" },
            "unit": "frames", "requested": requested, "completed": done, "count": done,
            "frame_before": before, "frame": self.frame, "state": "frozen",
        });
        if done < requested {
            reply["reason"] = json!("host_deadline");
        }
        Ok(reply)
    }
}

#[test]
fn a_host_time_stop_is_continued_until_the_requested_frames_ran() {
    let mut adapter = HostLimited {
        budget: 40,
        frame: 100,
        requests: vec![],
    };
    let reply = advance_to_completion(json!({"frames": 100}), |p, c| adapter.call(p, c)).unwrap();
    assert_eq!(reply["status"], "completed");
    assert_eq!(reply["count"], 100);
    assert_eq!(reply["completed"], 100);
    assert_eq!(reply["requested"], 100);
    assert_eq!(reply["frame_before"], 100);
    assert_eq!(reply["frame"], 200);
    assert!(reply.get("reason").is_none());
    let counts: Vec<_> = adapter
        .requests
        .iter()
        .map(|(p, c)| (p["frames"].as_u64().unwrap(), *c))
        .collect();
    assert_eq!(counts, vec![(100, false), (60, true), (20, true)]);
}

#[test]
fn the_result_does_not_depend_on_where_host_time_cut_the_advance() {
    let mut fast = HostLimited {
        budget: u64::MAX,
        frame: 0,
        requests: vec![],
    };
    let mut slow = HostLimited {
        budget: 7,
        frame: 0,
        requests: vec![],
    };
    let a = advance_to_completion(json!({"frames": 50}), |p, c| fast.call(p, c)).unwrap();
    let b = advance_to_completion(json!({"frames": 50}), |p, c| slow.call(p, c)).unwrap();
    for key in ["status", "count", "frame", "frame_before", "requested"] {
        assert_eq!(a[key], b[key], "{key}");
    }
}

#[test]
fn other_interruptions_end_the_advance() {
    let reply = json!({"status":"interrupted","reason":"breakpoint","count":3,"state":"frozen"});
    assert!(continuation(&json!({"frames": 10}), &reply).is_none());
    let reply = json!({"status":"interrupted","reason":"cancelled","count":3,"state":"frozen"});
    assert!(continuation(&json!({"frames": 10}), &reply).is_none());
}

#[test]
fn a_breakpoint_during_a_continuation_reports_the_total_units() {
    let mut calls = 0;
    let reply = advance_to_completion(json!({"count": 10}), |params, _| {
        calls += 1;
        Ok::<_, String>(if calls == 1 {
            json!({"status":"interrupted","reason":"host_deadline","count":4,"state":"frozen"})
        } else {
            assert_eq!(params["count"], 6);
            json!({"status":"interrupted","reason":"breakpoint","count":2,"state":"frozen"})
        })
    })
    .unwrap();
    assert_eq!(reply["status"], "interrupted");
    assert_eq!(reply["reason"], "breakpoint");
    assert_eq!(reply["count"], 6);
}

#[test]
fn only_advance_methods_are_continued() {
    assert!(is_advance("step"));
    assert!(is_advance("step_instructions"));
    assert!(is_advance("step_input_polls"));
    assert!(!is_advance("read_memory"));
}
