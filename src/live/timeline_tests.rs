use super::*;
use crate::live::link::{Capabilities, EmulatorIdentity, FeatureCapabilities};
use crate::live::memory_batch::MemoryBatchCapability;

const RAM: usize = 64;
const MUTATING: &[&str] = &["step", "set_input", "save_state", "load_state", "resume"];

/// Deterministic fake machine. The emulator frame counter never rewinds on load (as in
/// Mednafen, PPSSPP, Mupen64Plus and Flycast) and get_state reports it beside the registers.
struct FakeMachine {
    caps: Capabilities,
    running: bool,
    emulator_frame: u64,
    ram: Vec<u8>,
    pc: u64,
    held: Vec<String>,
    calls: Vec<String>,
    /// Corrupt the machine on the n-th step after the next load (provoked divergence): RAM byte
    /// 7 (memory only) or, with `perturb_pc`, the program counter.
    perturb_after_load: Option<u64>,
    perturb_pc: bool,
    steps_since_load: Option<u64>,
    /// Make the next load_state fail with this adapter error kind and message. The guest still
    /// takes the file's state, as a restart-based adapter that replayed the checkpoint and
    /// rejected the result keeps the replayed guest frozen at that frame.
    load_error: Option<(&'static str, &'static str)>,
}

impl FakeMachine {
    fn new() -> Self {
        let identity: EmulatorIdentity = serde_json::from_value(json!({
            "system": "fake",
            "adapter": "fake",
            "launch_id": "launch-a",
            "cpu_targets": [
                {"id": "main", "default": true},
                {"id": "sub", "default": false}
            ]
        }))
        .unwrap();
        let memory_batch = MemoryBatchCapability::from_hello(
            &json!({"max_ranges": 2, "max_range_bytes": 16, "max_total_bytes": 32,
                "consistency": "frozen_boundary", "halt_kinds": ["frame_boundary"],
                "windows": [{"memory_type": "ram", "address": 0, "length": RAM}]}),
            &["ram".to_string()],
        )
        .unwrap();
        Self {
            caps: Capabilities {
                protocol_version: 1,
                methods: REQUIRED_METHODS.iter().map(|m| m.to_string()).collect(),
                memory_types: vec!["ram".into()],
                memory_regions: vec![],
                breakpoint_kinds: vec![],
                contracts: crate::contracts::ContractAdvertisement::Unreported,
                recording: None,
                features: FeatureCapabilities {
                    temporal_cancellation: None,
                    memory_batch: Some(memory_batch),
                    execution_speed: None,
                },
                identity,
            },
            running: false,
            emulator_frame: 0,
            ram: (0..RAM as u8).collect(),
            pc: 0x100,
            held: vec![],
            calls: vec![],
            perturb_after_load: None,
            perturb_pc: false,
            steps_since_load: None,
            load_error: None,
        }
    }

    fn mutations(&self) -> usize {
        self.calls
            .iter()
            .filter(|call| MUTATING.contains(&call.as_str()))
            .count()
    }

    fn advance_one(&mut self) {
        let input: u8 = self
            .held
            .iter()
            .map(|b| b.bytes().fold(0u8, |a, c| a.wrapping_add(c)))
            .fold(0u8, |a, c| a.wrapping_add(c));
        for i in 0..RAM {
            let prev = self.ram[(i + RAM - 1) % RAM];
            self.ram[i] = self.ram[i]
                .wrapping_mul(31)
                .wrapping_add(prev)
                .wrapping_add(input)
                .wrapping_add(i as u8);
        }
        // Registers depend on input only, so a RAM perturbation stays a memory-only divergence.
        self.pc = self
            .pc
            .wrapping_mul(6364136223846793005)
            .wrapping_add(u64::from(input) + 1);
        self.emulator_frame += 1;
        if let Some(steps) = self.steps_since_load.as_mut() {
            *steps += 1;
            if Some(*steps) == self.perturb_after_load {
                if self.perturb_pc {
                    self.pc ^= 0x40;
                } else {
                    self.ram[7] ^= 0x5a;
                }
                self.perturb_after_load = None;
            }
        }
    }

    fn snapshot(&self) -> (Vec<u8>, u64) {
        (self.ram.clone(), self.pc)
    }
}

impl EmulatorLink for FakeMachine {
    fn capabilities(&self) -> &Capabilities {
        &self.caps
    }

    fn call(&mut self, method: &str, params: Value) -> Result<Value, LinkError> {
        self.calls.push(method.to_string());
        let state = if self.running { "running" } else { "frozen" };
        match method {
            "status" => Ok(json!({"state": state, "frame": self.emulator_frame})),
            "get_state" => {
                let cpu = params.get("cpu").and_then(Value::as_str).unwrap_or("main");
                let pc = if cpu == "main" {
                    self.pc
                } else {
                    self.pc ^ 0xffff
                };
                Ok(
                    json!({"cpu": cpu, "execution_state": state, "frame": self.emulator_frame,
                    "state": {"pc": pc}}),
                )
            }
            "read_memory_batch" => {
                let ranges: Vec<BatchRange> = params["ranges"]
                    .as_array()
                    .unwrap()
                    .iter()
                    .map(|r| BatchRange {
                        memory_type: r["memory_type"].as_str().unwrap().to_string(),
                        address: r["address"].as_u64().unwrap(),
                        length: r["length"].as_u64().unwrap(),
                    })
                    .collect();
                let reads: Vec<Value> = ranges
                    .iter()
                    .enumerate()
                    .map(|(index, r)| {
                        let a = r.address as usize;
                        json!({"index": index, "memory_type": r.memory_type, "address": r.address,
                            "length": r.length, "hex": hex::encode(&self.ram[a..a + r.length as usize])})
                    })
                    .collect();
                let total: u64 = ranges.iter().map(|r| r.length).sum();
                Ok(json!({"state": "frozen", "consistency": "frozen_boundary",
                    "boundary": {"runtime_generation": "launch-a", "stop_epoch": "1",
                        "memory_mapping_epoch": "1", "clocks": []},
                    "reads": reads, "total_bytes": total}))
            }
            "set_input" => {
                self.held = serde_json::from_value(params["buttons"].clone()).unwrap();
                Ok(json!({"ok": true}))
            }
            "step" => {
                assert!(!self.running, "step while running");
                let n = params["frames"].as_u64().unwrap();
                for _ in 0..n {
                    self.advance_one();
                }
                Ok(
                    json!({"status": "completed", "completed": n, "state": "frozen",
                    "frame": self.emulator_frame}),
                )
            }
            "save_state" => {
                let path = params["path"].as_str().unwrap();
                std::fs::write(
                    path,
                    serde_json::to_vec(&json!({"ram": self.ram, "pc": self.pc})).unwrap(),
                )
                .unwrap();
                Ok(json!({"status": "completed", "path": path}))
            }
            "load_state" => {
                let path = params["path"].as_str().unwrap();
                let saved: Value = serde_json::from_slice(&std::fs::read(path).unwrap()).unwrap();
                self.ram = serde_json::from_value(saved["ram"].clone()).unwrap();
                self.pc = saved["pc"].as_u64().unwrap();
                self.steps_since_load = Some(0);
                if let Some((kind, message)) = self.load_error.take() {
                    return Err(LinkError::Emulator {
                        kind: kind.into(),
                        message: message.into(),
                    });
                }
                Ok(
                    json!({"status": "completed", "state": "frozen", "frame_counter_continuous": true}),
                )
            }
            "resume" => {
                self.running = true;
                Ok(json!({"state": "running"}))
            }
            "pause" => {
                self.running = false;
                Ok(json!({"state": "frozen"}))
            }
            other => panic!("unexpected call {other}"),
        }
    }
}

fn rows(n: usize, buttons: &[&str]) -> Vec<InputRow> {
    (0..n)
        .map(|_| InputRow {
            buttons: buttons.iter().map(|b| b.to_string()).collect(),
            axes: BTreeMap::new(),
        })
        .collect()
}

fn digest_sha(reply: &Value) -> String {
    reply["digest"]["sha256"].as_str().unwrap().to_string()
}

/// Record `total` frames one frame per advance call, with input changing over time, and return
/// the digest observed at every frame 0..=total.
fn record(
    machine: &mut FakeMachine,
    dir: &Path,
    interval: u64,
    total: usize,
) -> (Timeline, Vec<String>, Vec<(Vec<u8>, u64)>) {
    let (mut timeline, reply) =
        Timeline::start(machine, dir.to_path_buf(), Some(interval)).unwrap();
    let mut digests = vec![digest_sha(&reply)];
    let mut states = vec![machine.snapshot()];
    for frame in 0..total {
        let buttons: &[&str] = match frame % 7 {
            0 | 1 => &["a"],
            4 => &["down", "b"],
            _ => &[],
        };
        let reply = timeline.advance(machine, rows(1, buttons)).unwrap();
        assert_eq!(reply["frame"], json!(frame + 1));
        digests.push(digest_sha(&reply));
        states.push(machine.snapshot());
    }
    (timeline, digests, states)
}

#[test]
fn start_saves_checkpoint_zero_in_the_session_dir_and_reports_emucap_frame_numbering() {
    let dir = tempfile::tempdir().unwrap();
    let session = dir.path().join("timeline");
    let mut machine = FakeMachine::new();
    machine.emulator_frame = 1234;
    let (timeline, reply) = Timeline::start(&mut machine, session.clone(), None).unwrap();
    assert_eq!(reply["frame"], json!(0));
    assert_eq!(reply["emulator_frame"], json!(1234));
    assert_eq!(
        reply["checkpoint_interval"],
        json!(DEFAULT_CHECKPOINT_INTERVAL)
    );
    assert_eq!(timeline.checkpoint_frames(), vec![0]);
    assert!(session.join("checkpoint-000000000.state").is_file());
    assert!(session.join(MOVIE_FILE).is_file());
}

#[test]
fn start_rejects_a_running_guest_and_a_zero_interval_without_mutation() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    machine.running = true;
    let error = Timeline::start(&mut machine, dir.path().join("t"), None).unwrap_err();
    assert!(
        matches!(error, LinkError::Emulator { ref kind, .. } if kind == "bad_state"),
        "{error:?}"
    );
    assert_eq!(machine.mutations(), 0);
    assert!(!dir.path().join("t").exists());

    machine.running = false;
    let error = Timeline::start(&mut machine, dir.path().join("t"), Some(0)).unwrap_err();
    assert!(matches!(error, LinkError::Emulator { ref kind, .. } if kind == "bad_params"));
    assert_eq!(machine.mutations(), 0);
}

#[test]
fn start_rejects_an_adapter_without_the_composed_methods() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    machine.caps.methods.retain(|m| m != "load_state");
    let error = Timeline::start(&mut machine, dir.path().join("t"), None).unwrap_err();
    assert!(matches!(error, LinkError::Emulator { ref kind, .. } if kind == "unsupported"));
    assert_eq!(machine.calls, Vec::<String>::new());
}

#[test]
fn start_without_batch_reads_names_every_missing_prerequisite() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    machine.caps.methods.retain(|m| m != "read_memory_batch");
    machine.caps.features.memory_batch = None;
    let error = Timeline::start(&mut machine, dir.path().join("t"), None).unwrap_err();
    let LinkError::Emulator { kind, message } = error else {
        panic!("unexpected error")
    };
    assert_eq!(kind, "unsupported");
    assert!(message.contains("read_memory_batch"), "{message}");
    assert!(message.contains("memory_batch_capability"), "{message}");
    assert_eq!(machine.calls, Vec::<String>::new());
}

#[test]
fn unavailable_reason_is_none_only_when_every_prerequisite_is_present() {
    let all = Prerequisites {
        missing_methods: &[],
        memory_batch_capability: true,
        frame_step: true,
        instruction_snapshot_keys: false,
    };
    assert_eq!(unavailable_reason(&all), None);
    let no_frames = unavailable_reason(&Prerequisites {
        frame_step: false,
        ..all
    })
    .unwrap();
    assert!(no_frames.contains("frame units"), "{no_frames}");
    let snapshot = unavailable_reason(&Prerequisites {
        instruction_snapshot_keys: true,
        ..all
    })
    .unwrap();
    assert!(snapshot.contains("instruction snapshot keys"), "{snapshot}");
}

#[test]
fn advance_saves_a_checkpoint_at_every_interval_and_writes_the_shared_movie_grammar() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _) = Timeline::start(&mut machine, dir.path().join("t"), Some(10)).unwrap();
    let mut input = rows(12, &["a"]);
    input.extend(rows(13, &[]));
    let reply = timeline.advance(&mut machine, input).unwrap();
    assert_eq!(reply["frame"], json!(25));
    assert_eq!(reply["checkpoints_created"], json!([10, 20]));
    assert_eq!(timeline.checkpoint_frames(), vec![0, 10, 20]);
    assert_eq!(
        machine.held,
        Vec::<String>::new(),
        "input is released after recording"
    );
    let movie = std::fs::read_to_string(dir.path().join("t").join(MOVIE_FILE)).unwrap();
    let parsed = crate::input_movie::parse_movie(&movie).unwrap();
    assert_eq!(parsed.frames.len(), 25);
    assert_eq!(parsed.frames[11].buttons, vec!["a".to_string()]);
    assert!(parsed.frames[12].buttons.is_empty());
    assert_eq!(rows_from_movie(&movie).unwrap().len(), 25);
}

#[test]
fn seek_selects_the_nearest_checkpoint_at_or_before_the_target() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _, _) = record(&mut machine, &dir.path().join("t"), 10, 35);
    for (target, checkpoint) in [(25, 20), (30, 30), (9, 0), (35, 30), (0, 0), (10, 10)] {
        let reply = timeline.seek(&mut machine, target).unwrap();
        assert_eq!(reply["status"], json!("completed"));
        assert_eq!(reply["frame"], json!(target));
        assert_eq!(
            reply["checkpoint_used"],
            json!(checkpoint),
            "target {target}"
        );
        assert_eq!(reply["frames_rerun"], json!(target - checkpoint));
    }
}

#[test]
fn seek_backward_and_forward_restores_the_state_observed_while_recording() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, digests, states) = record(&mut machine, &dir.path().join("t"), 10, 47);
    for target in [3u64, 46, 0, 21, 20, 47, 13, 40, 39] {
        let reply = timeline.seek(&mut machine, target).unwrap();
        assert_eq!(
            digest_sha(&reply),
            digests[target as usize],
            "frame {target}"
        );
        assert_eq!(
            machine.snapshot(),
            states[target as usize],
            "frame {target}"
        );
        assert_eq!(reply["state"], json!("frozen"));
        assert!(!machine.running);
        assert_eq!(timeline.cursor_frame(), Some(target));
    }
}

/// Record in a few long advances so most frames carry only the register witness.
fn record_long(
    machine: &mut FakeMachine,
    dir: &Path,
    interval: u64,
    advances: &[usize],
) -> Timeline {
    let (mut timeline, _) = Timeline::start(machine, dir.to_path_buf(), Some(interval)).unwrap();
    for (index, &count) in advances.iter().enumerate() {
        let mut input = rows(count / 2, &["a"]);
        input.extend(rows(
            count - count / 2,
            if index % 2 == 0 { &["b"] } else { &[] },
        ));
        timeline.advance(machine, input).unwrap();
    }
    timeline
}

#[test]
fn seek_verifies_the_loaded_checkpoint_every_recorded_digest_and_every_register_witness() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 5, &[23]);
    let reply = timeline.seek(&mut machine, 4).unwrap();
    assert_eq!(reply["verified"]["full_digest_frames"], json!([0]));
    assert_eq!(reply["verified"]["register_witness_frames"], json!(4));
    let reply = timeline.seek(&mut machine, 15).unwrap();
    assert_eq!(reply["verified"]["full_digest_frames"], json!([15]));
    assert_eq!(reply["verified"]["register_witness_frames"], json!(0));
    let reply = timeline.seek(&mut machine, 23).unwrap();
    assert_eq!(reply["verified"]["full_digest_frames"], json!([20, 23]));
    assert_eq!(reply["verified"]["register_witness_frames"], json!(2));
    assert_eq!(
        reply["verified"]["target_has_recorded_full_digest"],
        json!(true)
    );
}

#[test]
fn a_register_divergence_fails_the_seek_at_the_exact_frame() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 10, &[40]);
    machine.perturb_after_load = Some(3);
    machine.perturb_pc = true;
    let reply = timeline.seek(&mut machine, 27).unwrap();
    assert_eq!(reply["status"], json!("failed"));
    assert_eq!(reply["error"], json!("timeline_divergence"));
    assert_eq!(reply["diverged_at_frame"], json!(23));
    assert_eq!(reply["checkpoint_used"], json!(20));
    assert_eq!(reply["evidence"], json!("registers"));
    assert_eq!(timeline.cursor_frame(), None);
    assert_eq!(machine.held, Vec::<String>::new());
    // Advancing from an unknown position is refused; a clean seek recovers.
    assert!(timeline.advance(&mut machine, rows(1, &[])).is_err());
    let reply = timeline.seek(&mut machine, 27).unwrap();
    assert_eq!(reply["status"], json!("completed"));
}

#[test]
fn a_memory_only_divergence_is_reported_at_the_next_recorded_full_digest() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 10, &[25, 2]);
    machine.perturb_after_load = Some(2);
    let reply = timeline.seek(&mut machine, 27).unwrap();
    assert_eq!(reply["status"], json!("failed"));
    assert_eq!(reply["diverged_at_frame"], json!(25));
    assert_eq!(reply["evidence"], json!("full_digest"));
    assert_eq!(reply["memory_differs"], json!(true));
    assert_eq!(reply["registers_differ"], json!(false));
}

#[test]
fn a_checkpoint_that_loads_into_a_different_state_is_reported_at_the_loaded_frame() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 10, &[25]);
    let path = dir.path().join("t").join("checkpoint-000000020.state");
    let mut saved: Value = serde_json::from_slice(&std::fs::read(&path).unwrap()).unwrap();
    saved["pc"] = json!(saved["pc"].as_u64().unwrap() ^ 1);
    std::fs::write(&path, serde_json::to_vec(&saved).unwrap()).unwrap();
    let reply = timeline.seek(&mut machine, 22).unwrap();
    assert_eq!(reply["status"], json!("failed"));
    assert_eq!(reply["diverged_at_frame"], json!(20));
    assert_eq!(reply["evidence"], json!("full_digest"));
    assert_eq!(reply["registers_differ"], json!(true));
    assert_eq!(reply["memory_differs"], json!(false));
}

#[test]
fn an_adapter_replay_divergence_on_load_is_a_divergence_at_the_checkpoint_and_the_session_continues() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 10, &[25]);
    let clean = timeline.seek(&mut machine, 22).unwrap();
    machine.load_error = Some((
        ADAPTER_REPLAY_DIVERGED,
        "replay diverged at frame 20: guest digest 02, the saved state records 01",
    ));
    let reply = timeline.seek(&mut machine, 22).unwrap();
    assert_eq!(reply["status"], json!("failed"));
    assert_eq!(reply["error"], json!("timeline_divergence"));
    assert_eq!(reply["diverged_at_frame"], json!(20));
    assert_eq!(reply["checkpoint_used"], json!(20));
    assert_eq!(reply["evidence"], json!("adapter_replay_digest"));
    assert_eq!(reply["state"], json!("frozen"));
    assert_eq!(reply["load"]["error"]["kind"], json!(ADAPTER_REPLAY_DIVERGED));
    assert!(reply["load"]["error"]["message"]
        .as_str()
        .unwrap()
        .contains("replay diverged at frame 20"));
    assert_eq!(timeline.cursor_frame(), None);
    let after = timeline.seek(&mut machine, 22).unwrap();
    assert_eq!(after["status"], json!("completed"));
    assert_eq!(after["digest"], clean["digest"]);
}

#[test]
fn a_failed_checkpoint_load_names_the_checkpoint() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 10, &[25]);
    machine.load_error = Some(("bad_params", "the state file is not a savestate"));
    let error = timeline.seek(&mut machine, 22).unwrap_err();
    match error {
        LinkError::Emulator { kind, message } => {
            assert_eq!(kind, "timeline_load_failed");
            assert!(message.contains("frame 20 checkpoint"), "{message}");
            assert!(message.contains("bad_params"), "{message}");
            assert!(message.contains("the state file is not a savestate"), "{message}");
        }
        other => panic!("unexpected error {other:?}"),
    }
    assert_eq!(timeline.cursor_frame(), None);
    assert_eq!(timeline.seek(&mut machine, 22).unwrap()["status"], json!("completed"));
}

#[test]
fn a_memory_only_divergence_between_witnesses_is_not_detected_and_not_claimed() {
    // Documented limit: memory that diverges after the last full digest passed, without touching
    // registers, is only visible in the returned digest, which callers compare with what they
    // observed.
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let mut timeline = record_long(&mut machine, &dir.path().join("t"), 10, &[25]);
    let clean = timeline.seek(&mut machine, 15).unwrap();
    machine.perturb_after_load = Some(2);
    let reply = timeline.seek(&mut machine, 15).unwrap();
    assert_eq!(reply["status"], json!("completed"));
    assert_ne!(reply["digest"], clean["digest"]);
}

#[test]
fn seeking_twice_to_the_same_frame_gives_the_same_state() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _, _) = record(&mut machine, &dir.path().join("t"), 10, 30);
    let first = timeline.seek(&mut machine, 17).unwrap();
    let state = machine.snapshot();
    let second = timeline.seek(&mut machine, 17).unwrap();
    assert_eq!(first["digest"], second["digest"]);
    assert_eq!(machine.snapshot(), state);
}

#[test]
fn the_emulator_counter_is_reported_but_never_used_as_the_frame_number() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, digests, _) = record(&mut machine, &dir.path().join("t"), 10, 20);
    let reply = timeline.seek(&mut machine, 5).unwrap();
    assert_eq!(reply["frame"], json!(5));
    // The fake counter kept counting through the load: 20 recorded + 5 re-run frames.
    assert_eq!(reply["emulator_frame"], json!(25));
    assert_eq!(digest_sha(&reply), digests[5]);
}

#[test]
fn out_of_range_seek_is_rejected_without_changing_the_guest() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _, _) = record(&mut machine, &dir.path().join("t"), 10, 12);
    let before = machine.snapshot();
    let mutations = machine.mutations();
    let error = timeline.seek(&mut machine, 13).unwrap_err();
    assert!(
        matches!(error, LinkError::Emulator { ref kind, ref message }
        if kind == "bad_params" && message.contains("0..=12")),
        "{error:?}"
    );
    assert_eq!(machine.mutations(), mutations);
    assert_eq!(machine.snapshot(), before);
    assert_eq!(timeline.cursor_frame(), Some(12));
}

#[test]
fn seek_while_running_is_rejected_without_changing_the_guest() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _, _) = record(&mut machine, &dir.path().join("t"), 10, 12);
    machine.running = true;
    let before = machine.snapshot();
    let mutations = machine.mutations();
    let error = timeline.seek(&mut machine, 3).unwrap_err();
    assert!(matches!(error, LinkError::Emulator { ref kind, .. } if kind == "bad_state"));
    assert_eq!(machine.mutations(), mutations);
    assert_eq!(machine.snapshot(), before);
    assert!(machine.running);
}

#[test]
fn advance_continues_only_from_the_end_and_from_an_unchanged_guest() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _, _) = record(&mut machine, &dir.path().join("t"), 10, 15);
    timeline.seek(&mut machine, 5).unwrap();
    let mutations = machine.mutations();
    let error = timeline.advance(&mut machine, rows(1, &[])).unwrap_err();
    assert!(
        matches!(error, LinkError::Emulator { ref kind, ref message }
        if kind == "bad_state" && message.contains("seek to 15")),
        "{error:?}"
    );
    assert_eq!(machine.mutations(), mutations);

    timeline.seek(&mut machine, 15).unwrap();
    machine.call("step", json!({"frames": 1})).unwrap();
    let mutations = machine.mutations();
    let error = timeline.advance(&mut machine, rows(1, &[])).unwrap_err();
    assert!(
        matches!(error, LinkError::Emulator { ref kind, ref message }
        if kind == "bad_state" && message.contains("changed outside")),
        "{error:?}"
    );
    assert_eq!(machine.mutations(), mutations);
    assert_eq!(timeline.end_frame(), 15);

    timeline.seek(&mut machine, 15).unwrap();
    let reply = timeline.advance(&mut machine, rows(5, &["a"])).unwrap();
    assert_eq!(reply["frame"], json!(20));
    assert_eq!(timeline.checkpoint_frames(), vec![0, 10, 20]);
}

#[test]
fn a_new_generation_cannot_use_the_old_timeline() {
    let dir = tempfile::tempdir().unwrap();
    let mut machine = FakeMachine::new();
    let (mut timeline, _, _) = record(&mut machine, &dir.path().join("t"), 10, 5);
    machine.caps.identity.launch_id = Some("launch-b".into());
    let mutations = machine.mutations();
    let error = timeline.seek(&mut machine, 2).unwrap_err();
    assert!(matches!(error, LinkError::Emulator { ref kind, .. } if kind == "bad_state"));
    assert_eq!(machine.mutations(), mutations);
}

#[test]
fn end_removes_every_checkpoint_and_the_movie() {
    let dir = tempfile::tempdir().unwrap();
    let session = dir.path().join("t");
    let mut machine = FakeMachine::new();
    let (timeline, _, _) = record(&mut machine, &session, 10, 30);
    assert_eq!(std::fs::read_dir(&session).unwrap().count(), 5);
    let reply = timeline.end();
    assert_eq!(reply["removed"], json!(true));
    assert_eq!(reply["checkpoints_removed"], json!(4));
    assert!(!session.exists());
}

#[test]
fn start_refuses_a_directory_that_already_holds_files() {
    let dir = tempfile::tempdir().unwrap();
    std::fs::write(dir.path().join("other"), b"x").unwrap();
    let mut machine = FakeMachine::new();
    let error = Timeline::start(&mut machine, dir.path().to_path_buf(), None).unwrap_err();
    assert!(matches!(error, LinkError::Emulator { ref kind, .. } if kind == "bad_state"));
    assert!(dir.path().join("other").is_file());
}

#[test]
fn movie_rows_must_be_dense_from_zero() {
    assert_eq!(rows_from_movie("0:a\n1:\n2:b,a\n").unwrap().len(), 3);
    assert!(rows_from_movie("0:a\n2:b\n").is_err());
    assert!(rows_from_movie("1:a\n").is_err());
    assert!(rows_from_movie("").is_err());
    let axes = rows_from_movie("0:{\"buttons\":[\"a\"],\"axes\":{\"lx\":5}}\n").unwrap();
    assert_eq!(axes[0].axes["lx"], 5);
}
