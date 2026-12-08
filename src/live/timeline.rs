//! Timeline: seek a frozen guest to a recorded frame.
//!
//! Built only from already-qualified primitives: frame step, save/load and replay of the
//! recorded per-frame inputs. No adapter carries timeline-specific code.
//!
//! * Frame numbers are counted here: frames advanced through the timeline since `start`. The
//!   emulator's own frame counter is reported separately because several adapters do not rewind
//!   it on load.
//! * While recording, every `interval` frames a checkpoint (save_state at a frame boundary) and
//!   its state digest are kept in the session directory; the per-frame inputs are kept in the
//!   shared input-movie grammar (`frame-full-state-1`, `movie.txt`).
//! * `seek(x)` loads the nearest checkpoint at or before `x` and steps frame by frame, re-applying
//!   the recorded inputs. Every checkpoint passed, including the loaded one, is compared with its
//!   recorded digest; a mismatch fails the seek and names the frame. A rejected seek (out of
//!   range, not frozen, other generation) performs no emulator mutation.

use std::collections::BTreeMap;
use std::io::Write as _;
use std::path::{Path, PathBuf};

use serde_json::{json, Map, Value};
use sha2::{Digest, Sha256};

use crate::live::link::{EmulatorLink, LinkError};
use crate::live::memory_batch::{self, BatchRange};
use crate::live::tools::{self, StepUnit, ToolOutput};

/// Catalog feature and the debug-surface methods this module backs.
pub const FEATURE: &str = "execution.timeline-seek";
pub const METHODS: &[&str] = &[
    "timeline_start",
    "timeline_advance",
    "timeline_seek",
    "timeline_end",
];
pub const DEFAULT_CHECKPOINT_INTERVAL: u64 = 60;
pub const MAX_CHECKPOINT_INTERVAL: u64 = crate::live::temporal::MAX_SYNC_ADVANCE_COUNT;
/// Frames one `advance` call may record.
pub const MAX_ADVANCE_FRAMES: u64 = crate::live::temporal::MAX_SYNC_ADVANCE_COUNT;
/// Frames one timeline may hold (one hour at 60 frames per second).
pub const MAX_RECORDED_FRAMES: u64 = 216_000;
/// Adapter methods the timeline composes. `read_memory_batch` supplies the full-memory digest.
pub const REQUIRED_METHODS: &[&str] = &[
    "status",
    "pause",
    "step",
    "set_input",
    "save_state",
    "load_state",
    "get_state",
    "read_memory_batch",
];
pub const MOVIE_FILE: &str = "movie.txt";
/// Adapter error kind of a restart-based load_state whose replay reached the saved frame in a
/// state that differs from the saved one. The adapter keeps the replayed guest frozen there.
pub const ADAPTER_REPLAY_DIVERGED: &str = "state_replay_diverged";
pub const FRAME_NUMBERING: &str =
    "frames advanced through the timeline since timeline_start (counted by emucap, not by the emulator)";
pub const DIGEST_SCOPE: &str = "sha256 over get_state.state of every status.cpu_targets entry (canonical JSON) and every byte of every status.memory_batch_capability window";

fn bad(kind: &str, message: impl Into<String>) -> LinkError {
    LinkError::Emulator {
        kind: kind.into(),
        message: message.into(),
    }
}

fn bad_params(message: impl Into<String>) -> LinkError {
    bad("bad_params", message)
}

fn bad_state(message: impl Into<String>) -> LinkError {
    bad("bad_state", message)
}

/// The controller state held while the guest advances from frame `f` to `f + 1`.
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct InputRow {
    pub buttons: Vec<String>,
    pub axes: BTreeMap<String, i64>,
}

impl InputRow {
    fn movie_line(&self, frame: u64) -> String {
        if self.axes.is_empty() {
            format!("{frame}:{}\n", self.buttons.join(","))
        } else {
            format!(
                "{frame}:{}\n",
                json!({"buttons": self.buttons, "axes": self.axes})
            )
        }
    }
}

/// Parse dense movie rows (offsets 0..n-1, one full controller state per frame) in the shared
/// input-movie grammar.
pub fn rows_from_movie(text: &str) -> Result<Vec<InputRow>, String> {
    let movie = crate::input_movie::parse_movie_bounded(text, MAX_ADVANCE_FRAMES as usize)?;
    if movie.frames.is_empty() {
        return Err("movie contains no frame rows".into());
    }
    let mut rows = Vec::with_capacity(movie.frames.len());
    for (expected, frame) in movie.frames.into_iter().enumerate() {
        if frame.frame != expected as u64 {
            return Err(format!(
                "movie offsets must be dense from zero: expected {expected}, got {}",
                frame.frame
            ));
        }
        rows.push(InputRow {
            buttons: frame.buttons,
            axes: frame.axes,
        });
    }
    Ok(rows)
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct StateDigest {
    pub sha256: String,
    pub registers_sha256: String,
    pub memory_sha256: String,
    pub memory_bytes: u64,
}

impl StateDigest {
    pub fn to_json(&self) -> Value {
        json!({
            "sha256": self.sha256,
            "registers_sha256": self.registers_sha256,
            "memory_sha256": self.memory_sha256,
            "memory_bytes": self.memory_bytes,
        })
    }
}

fn hex_sha(bytes: &[u8]) -> String {
    hex::encode(Sha256::digest(bytes))
}

/// Methods the timeline needs that the adapter does not advertise.
pub fn missing_methods(link: &dyn EmulatorLink) -> Vec<&'static str> {
    let methods = &link.capabilities().methods;
    REQUIRED_METHODS
        .iter()
        .copied()
        .filter(|required| !methods.iter().any(|method| method == required))
        .collect()
}

/// Status constraint naming why the timeline is not advertised. Server-composite exceptions use
/// the same key for adapters blocked by qualification.
pub const UNAVAILABLE_REASON_KEY: &str = "execution.timeline-seek.unavailable_reason";

/// What the timeline composes from, as seen in one adapter's advertisement.
#[derive(Debug, Clone, Copy)]
pub struct Prerequisites<'a> {
    /// `REQUIRED_METHODS` the adapter does not advertise.
    pub missing_methods: &'a [&'a str],
    pub memory_batch_capability: bool,
    /// Whether `step` admits frame units.
    pub frame_step: bool,
    /// Whether the profile requires instruction snapshot keys for save/load.
    pub instruction_snapshot_keys: bool,
}

/// Why the timeline cannot be composed on this adapter, naming every missing prerequisite, or
/// `None` when all are present.
pub fn unavailable_reason(prerequisites: &Prerequisites<'_>) -> Option<String> {
    let mut missing = Vec::new();
    if !prerequisites.missing_methods.is_empty() {
        missing.push(format!(
            "adapter methods {:?}",
            prerequisites.missing_methods
        ));
    }
    if !prerequisites.memory_batch_capability {
        missing.push(
            "an advertised memory_batch_capability (the full-memory state digest reads every byte of its windows)"
                .to_string(),
        );
    }
    if !prerequisites.frame_step {
        missing.push("frame units for step".to_string());
    }
    let mut reason = if missing.is_empty() {
        String::new()
    } else {
        format!("the adapter does not provide {}", missing.join(", "))
    };
    if prerequisites.instruction_snapshot_keys {
        if !reason.is_empty() {
            reason.push_str("; ");
        }
        reason.push_str(
            "timeline checkpoints use plain save_state and this profile requires instruction snapshot keys",
        );
    }
    (!reason.is_empty()).then(|| format!("timeline is unavailable: {reason}"))
}

fn require_capable(link: &dyn EmulatorLink) -> Result<(), LinkError> {
    let missing = missing_methods(link);
    let reason = unavailable_reason(&Prerequisites {
        missing_methods: &missing,
        memory_batch_capability: link.capabilities().features.memory_batch.is_some(),
        frame_step: true,
        instruction_snapshot_keys: crate::live::snapshot::supported(link),
    });
    match reason {
        Some(reason) => Err(bad("unsupported", reason)),
        None => Ok(()),
    }
}

/// The adapter's current execution state and frame counter, from one `status` call.
fn live_status(link: &mut dyn EmulatorLink) -> Result<(String, Option<u64>), LinkError> {
    let status = link.call("status", json!({}))?;
    let state = status
        .get("state")
        .and_then(Value::as_str)
        .unwrap_or("unknown")
        .to_string();
    Ok((state, status.get("frame").and_then(Value::as_u64)))
}

fn require_frozen(link: &mut dyn EmulatorLink, when: &str) -> Result<Option<u64>, LinkError> {
    let (state, frame) = live_status(link)?;
    if state != "frozen" {
        return Err(bad_state(format!(
            "timeline requires a frozen guest {when}; execution state is {state}"
        )));
    }
    Ok(frame)
}

/// Digest the current frozen state: every advertised CPU's get_state.state plus every byte of
/// every advertised batch window.
pub fn state_digest(link: &mut dyn EmulatorLink) -> Result<StateDigest, LinkError> {
    let registers_sha256 = registers_digest(link)?;
    let (memory_sha256, memory_bytes) = memory_digest(link)?;
    let sha256 =
        hex_sha(format!("registers:{registers_sha256}\nmemory:{memory_sha256}\n").as_bytes());
    Ok(StateDigest {
        sha256,
        registers_sha256,
        memory_sha256,
        memory_bytes,
    })
}

/// Canonical digest of get_state.state for every advertised CPU target: the per-frame witness.
pub fn registers_digest(link: &mut dyn EmulatorLink) -> Result<String, LinkError> {
    let targets: Vec<Option<String>> = {
        let ids: Vec<Option<String>> = link
            .capabilities()
            .identity
            .cpu_targets
            .iter()
            .map(|target| Some(target.id.clone()))
            .collect();
        if ids.is_empty() {
            vec![None]
        } else {
            ids
        }
    };
    let mut registers = Map::new();
    for target in targets {
        let params = match &target {
            Some(id) => json!({ "cpu": id }),
            None => json!({}),
        };
        let reply = link.call("get_state", params)?;
        if let Some(state) = reply.get("execution_state").and_then(Value::as_str) {
            if state != "frozen" {
                return Err(bad_state(format!(
                    "get_state reported {state} while digesting a timeline state"
                )));
            }
        }
        let state = reply.get("state").cloned().ok_or_else(|| {
            LinkError::Protocol(
                "get_state reply has no state object for the timeline digest".into(),
            )
        })?;
        registers.insert(target.unwrap_or_else(|| "default".into()), state);
    }
    Ok(hex_sha(
        crate::track::observe::canonical_json(&Value::Object(registers)).as_bytes(),
    ))
}

/// Digest of every byte of every advertised batch window, and the byte count.
pub fn memory_digest(link: &mut dyn EmulatorLink) -> Result<(String, u64), LinkError> {
    let capability = link
        .capabilities()
        .features
        .memory_batch
        .clone()
        .ok_or_else(|| bad("unsupported", "memory_batch capability is not advertised"))?;
    let generation = link.capabilities().identity.launch_id.clone();
    let per_range = capability
        .max_range_bytes
        .min(capability.max_total_bytes)
        .max(1);
    let mut memory = Sha256::new();
    let mut memory_bytes = 0u64;
    for window in &capability.windows {
        let mut ranges = Vec::new();
        let mut offset = 0u64;
        while offset < window.length {
            let length = per_range.min(window.length - offset);
            ranges.push(BatchRange {
                memory_type: window.memory_type.clone(),
                address: window.address + offset,
                length,
            });
            offset += length;
        }
        let mut window_hash = Sha256::new();
        let mut window_bytes = 0u64;
        let mut batch: Vec<BatchRange> = Vec::new();
        let mut batch_bytes = 0u64;
        let flush = |batch: &mut Vec<BatchRange>,
                     link: &mut dyn EmulatorLink,
                     window_hash: &mut Sha256,
                     window_bytes: &mut u64|
         -> Result<(), LinkError> {
            if batch.is_empty() {
                return Ok(());
            }
            let reply = link.call(memory_batch::METHOD, json!({ "ranges": batch }))?;
            memory_batch::verify_reply(batch, &reply, generation.as_deref())?;
            for read in reply
                .get("reads")
                .and_then(Value::as_array)
                .into_iter()
                .flatten()
            {
                let hex = read.get("hex").and_then(Value::as_str).unwrap_or_default();
                let bytes = hex::decode(hex).map_err(|error| {
                    LinkError::Protocol(format!("memory batch hex is invalid: {error}"))
                })?;
                *window_bytes += bytes.len() as u64;
                window_hash.update(&bytes);
            }
            batch.clear();
            Ok(())
        };
        for range in ranges {
            if !batch.is_empty()
                && (batch.len() as u64 >= capability.max_ranges
                    || batch_bytes + range.length > capability.max_total_bytes)
            {
                flush(&mut batch, link, &mut window_hash, &mut window_bytes)?;
                batch_bytes = 0;
            }
            batch_bytes += range.length;
            batch.push(range);
        }
        flush(&mut batch, link, &mut window_hash, &mut window_bytes)?;
        if window_bytes != window.length {
            return Err(LinkError::Protocol(format!(
                "timeline digest read {window_bytes} of {} bytes from {}",
                window.length, window.memory_type
            )));
        }
        memory.update(
            format!(
                "{}:{}:{}:",
                window.memory_type, window.address, window.length
            )
            .as_bytes(),
        );
        memory.update(window_hash.finalize());
        memory_bytes += window_bytes;
    }
    Ok((hex::encode(memory.finalize()), memory_bytes))
}

fn json_of(output: ToolOutput) -> Value {
    match output {
        ToolOutput::Json(value) => value,
        ToolOutput::Image { .. } => Value::Null,
    }
}

fn step_one_frame(link: &mut dyn EmulatorLink, frame: u64) -> Result<(), LinkError> {
    let reply = json_of(tools::step(link, 1, StepUnit::Frames, None)?);
    if let Some(status) = reply.get("status").and_then(Value::as_str) {
        if status != "completed" {
            return Err(bad(
                "timeline_step_incomplete",
                format!("step from timeline frame {frame} returned status {status}: {reply}"),
            ));
        }
    }
    if let Some(completed) = reply.get("completed").and_then(Value::as_u64) {
        if completed != 1 {
            return Err(bad(
                "timeline_step_incomplete",
                format!("step from timeline frame {frame} completed {completed} frames, not 1"),
            ));
        }
    }
    Ok(())
}

fn apply_row(link: &mut dyn EmulatorLink, row: &InputRow) -> Result<(), LinkError> {
    tools::set_controller_state(link, 0, &row.buttons, &row.axes).map(|_| ())
}

fn release_input(link: &mut dyn EmulatorLink) -> Result<(), LinkError> {
    tools::set_input(link, 0, &[]).map(|_| ())
}

#[derive(Debug, Clone)]
struct Checkpoint {
    path: PathBuf,
    bytes: u64,
}

/// One recorded frame: the input held while advancing from frame `f` to `f + 1`, and the
/// register witness observed at frame `f + 1`.
#[derive(Debug, Clone)]
struct RecordedFrame {
    input: InputRow,
    registers_after: String,
}

/// What a seek compares at a frame it reaches.
enum Witness<'a> {
    Full(&'a StateDigest),
    Registers(&'a str),
}

#[derive(Debug)]
pub struct Timeline {
    dir: PathBuf,
    launch_id: Option<String>,
    interval: u64,
    frames: Vec<RecordedFrame>,
    checkpoints: BTreeMap<u64, Checkpoint>,
    /// Full digests observed while recording: every checkpoint and every advance endpoint.
    observed: BTreeMap<u64, StateDigest>,
    /// Where the guest is, as left by the last completed timeline operation, and its digest.
    /// `None` after a failed or interrupted operation until the next successful seek.
    cursor: Option<(u64, StateDigest)>,
}

impl Timeline {
    /// Begin a timeline at the current frozen state (timeline frame 0). `dir` must not exist or
    /// be empty; it holds checkpoints and the recorded movie until `end`.
    pub fn start(
        link: &mut dyn EmulatorLink,
        dir: PathBuf,
        interval: Option<u64>,
    ) -> Result<(Self, Value), LinkError> {
        let interval = interval.unwrap_or(DEFAULT_CHECKPOINT_INTERVAL);
        if interval == 0 || interval > MAX_CHECKPOINT_INTERVAL {
            return Err(bad_params(format!(
                "checkpoint_interval must be 1..={MAX_CHECKPOINT_INTERVAL}"
            )));
        }
        require_capable(link)?;
        let emulator_frame = require_frozen(link, "to start a timeline")?;
        if dir.exists() {
            let empty = std::fs::read_dir(&dir)
                .map(|mut entries| entries.next().is_none())
                .unwrap_or(false);
            if !empty {
                return Err(bad_state(format!(
                    "timeline directory {} already holds files",
                    dir.display()
                )));
            }
        }
        std::fs::create_dir_all(&dir).map_err(|error| {
            LinkError::Protocol(format!("cannot create timeline directory: {error}"))
        })?;
        std::fs::write(dir.join(MOVIE_FILE), b"").map_err(|error| {
            LinkError::Protocol(format!("cannot create timeline movie: {error}"))
        })?;
        let mut timeline = Self {
            dir,
            launch_id: link.capabilities().identity.launch_id.clone(),
            interval,
            frames: Vec::new(),
            checkpoints: BTreeMap::new(),
            observed: BTreeMap::new(),
            cursor: None,
        };
        let digest = match timeline.save_checkpoint(link, 0) {
            Ok(digest) => digest,
            Err(error) => {
                let _ = std::fs::remove_dir_all(&timeline.dir);
                return Err(error);
            }
        };
        timeline.cursor = Some((0, digest.clone()));
        let reply = json!({
            "status": "completed",
            "state": "frozen",
            "frame": 0,
            "recorded_frames": 0,
            "checkpoint_interval": interval,
            "checkpoint": {"frame": 0, "bytes": timeline.checkpoints[&0].bytes},
            "digest": digest.to_json(),
            "emulator_frame": emulator_frame,
            "session_dir": timeline.dir.display().to_string(),
            "frame_numbering": FRAME_NUMBERING,
            "digest_scope": DIGEST_SCOPE,
        });
        Ok((timeline, reply))
    }

    pub fn dir(&self) -> &Path {
        &self.dir
    }

    pub fn launch_id(&self) -> Option<&str> {
        self.launch_id.as_deref()
    }

    /// Last recorded frame (inclusive upper bound of a seek).
    pub fn end_frame(&self) -> u64 {
        self.frames.len() as u64
    }

    pub fn cursor_frame(&self) -> Option<u64> {
        self.cursor.as_ref().map(|(frame, _)| *frame)
    }

    pub fn checkpoint_frames(&self) -> Vec<u64> {
        self.checkpoints.keys().copied().collect()
    }

    pub fn summary(&self) -> Value {
        json!({
            "recorded_frames": self.end_frame(),
            "seekable_range": [0, self.end_frame()],
            "cursor_frame": self.cursor_frame(),
            "checkpoint_interval": self.interval,
            "checkpoints": self.checkpoint_frames(),
            "checkpoint_bytes": self.checkpoints.values().map(|c| c.bytes).sum::<u64>(),
            "full_digest_frames": self.observed.keys().copied().collect::<Vec<_>>(),
            "session_dir": self.dir.display().to_string(),
            "launch_id": self.launch_id,
        })
    }

    fn require_generation(&self, link: &dyn EmulatorLink) -> Result<(), LinkError> {
        let live = link.capabilities().identity.launch_id.as_deref();
        if live != self.launch_id.as_deref() {
            return Err(bad_state(format!(
                "timeline belongs to launch {:?}, the connected generation is {live:?}; end it and start a new timeline",
                self.launch_id
            )));
        }
        Ok(())
    }

    fn save_checkpoint(
        &mut self,
        link: &mut dyn EmulatorLink,
        frame: u64,
    ) -> Result<StateDigest, LinkError> {
        let path = self.dir.join(format!("checkpoint-{frame:09}.state"));
        let path_text = path.to_string_lossy().into_owned();
        let reply = json_of(tools::save_state_with_key(link, &path_text, None)?);
        if reply.get("status").and_then(Value::as_str) == Some("failed") {
            return Err(bad(
                "timeline_checkpoint_failed",
                format!("save_state for timeline frame {frame} failed: {reply}"),
            ));
        }
        let bytes = std::fs::metadata(&path).map(|m| m.len()).map_err(|error| {
            bad(
                "timeline_checkpoint_failed",
                format!(
                    "save_state for timeline frame {frame} left no file at {}: {error}",
                    path.display()
                ),
            )
        })?;
        require_frozen(link, "after a checkpoint save")?;
        let digest = state_digest(link)?;
        self.checkpoints.insert(frame, Checkpoint { path, bytes });
        self.observed.insert(frame, digest.clone());
        Ok(digest)
    }

    fn append_movie(&self, first_frame: u64, rows: &[InputRow]) -> Result<(), LinkError> {
        let mut text = String::new();
        for (index, row) in rows.iter().enumerate() {
            text.push_str(&row.movie_line(first_frame + index as u64));
        }
        std::fs::OpenOptions::new()
            .append(true)
            .open(self.dir.join(MOVIE_FILE))
            .and_then(|mut file| file.write_all(text.as_bytes()))
            .map_err(|error| LinkError::Protocol(format!("cannot append timeline movie: {error}")))
    }

    /// Record `rows` from the end of the recording: apply each row, step one frame, keep the
    /// register witness, and save a checkpoint at every multiple of the interval. The guest must
    /// still be in the state the last timeline operation left at the end of the recording.
    pub fn advance(
        &mut self,
        link: &mut dyn EmulatorLink,
        rows: Vec<InputRow>,
    ) -> Result<Value, LinkError> {
        self.require_generation(link)?;
        if rows.is_empty() || rows.len() as u64 > MAX_ADVANCE_FRAMES {
            return Err(bad_params(format!(
                "advance must record 1..={MAX_ADVANCE_FRAMES} frames"
            )));
        }
        let end = self.end_frame();
        if end + rows.len() as u64 > MAX_RECORDED_FRAMES {
            return Err(bad_params(format!(
                "a timeline holds at most {MAX_RECORDED_FRAMES} frames; {end} are recorded"
            )));
        }
        let expected = match &self.cursor {
            Some((frame, digest)) if *frame == end => digest.clone(),
            Some((frame, _)) => {
                return Err(bad_state(format!(
                    "the guest is at timeline frame {frame}; recording continues only from the end (frame {end}); seek to {end} first"
                )))
            }
            None => {
                return Err(bad_state(
                    "the timeline position is unknown after a failed operation; seek to a frame first",
                ))
            }
        };
        require_frozen(link, "to record")?;
        let live = state_digest(link)?;
        if live != expected {
            return Err(bad_state(format!(
                "the guest changed outside the timeline since frame {end} (expected digest {}, live {}); seek to a frame to continue",
                expected.sha256, live.sha256
            )));
        }

        self.cursor = None;
        let mut created = Vec::new();
        let outcome = self.record_rows(link, &rows, &mut created);
        let release = release_input(link);
        let recorded = self.end_frame() - end;
        self.append_movie(end, &rows[..recorded as usize])?;
        if let Err(error) = outcome.and(release) {
            return Err(bad(
                "timeline_interrupted",
                format!(
                    "recording stopped after {recorded} of {} frames (timeline frame {}): {error}; seek to a frame before continuing",
                    rows.len(),
                    self.end_frame()
                ),
            ));
        }
        let new_end = self.end_frame();
        let digest = match self.observed.get(&new_end) {
            Some(digest) => digest.clone(),
            None => {
                let digest = state_digest(link)?;
                self.observed.insert(new_end, digest.clone());
                digest
            }
        };
        let emulator_frame = require_frozen(link, "after recording")?;
        self.cursor = Some((new_end, digest.clone()));
        Ok(json!({
            "status": "completed",
            "state": "frozen",
            "frame": new_end,
            "recorded_frames": new_end,
            "advanced": recorded,
            "checkpoints_created": created,
            "digest": digest.to_json(),
            "emulator_frame": emulator_frame,
            "frame_numbering": FRAME_NUMBERING,
        }))
    }

    fn record_rows(
        &mut self,
        link: &mut dyn EmulatorLink,
        rows: &[InputRow],
        created: &mut Vec<u64>,
    ) -> Result<(), LinkError> {
        let mut held: Option<&InputRow> = None;
        for row in rows {
            if held != Some(row) {
                apply_row(link, row)?;
                held = Some(row);
            }
            let frame = self.end_frame();
            step_one_frame(link, frame)?;
            let registers_after = registers_digest(link)?;
            self.frames.push(RecordedFrame {
                input: row.clone(),
                registers_after,
            });
            let reached = frame + 1;
            if reached % self.interval == 0 {
                self.save_checkpoint(link, reached)?;
                created.push(reached);
            }
        }
        Ok(())
    }

    fn witness(&self, frame: u64) -> Witness<'_> {
        match self.observed.get(&frame) {
            Some(digest) => Witness::Full(digest),
            None => Witness::Registers(&self.frames[frame as usize - 1].registers_after),
        }
    }

    /// Bring the frozen guest to timeline frame `target`.
    pub fn seek(&mut self, link: &mut dyn EmulatorLink, target: u64) -> Result<Value, LinkError> {
        self.require_generation(link)?;
        let end = self.end_frame();
        if target > end {
            return Err(bad_params(format!(
                "frame {target} is outside the recording; seekable frames are 0..={end}"
            )));
        }
        require_frozen(link, "to seek")?;
        let (loaded, checkpoint) = self
            .checkpoints
            .range(..=target)
            .next_back()
            .map(|(frame, checkpoint)| (*frame, checkpoint.clone()))
            .ok_or_else(|| bad_state("timeline has no checkpoint at or before the target"))?;

        let started = std::time::Instant::now();
        self.cursor = None;
        let path = checkpoint.path.to_string_lossy().into_owned();
        let load_reply = match tools::load_state(link, &path) {
            Ok(output) => json_of(output),
            Err(LinkError::Emulator { kind, message }) if kind == ADAPTER_REPLAY_DIVERGED => {
                // A restart-based adapter replayed the checkpoint to its frame and found the guest
                // differs from the saved state there. It keeps the replayed guest frozen at that
                // frame; confirm that before saying so.
                require_frozen(link, "after the adapter rejected the checkpoint load")?;
                let load = json!({"status": "failed", "error": {"kind": kind, "message": message}});
                return Ok(divergence(
                    loaded,
                    loaded,
                    "adapter_replay_digest",
                    json!({}),
                    &load,
                ));
            }
            Err(LinkError::Emulator { kind, message }) => {
                return Err(bad(
                    "timeline_load_failed",
                    format!(
                        "load_state of the frame {loaded} checkpoint failed ({kind}): {message}; the timeline position is unknown"
                    ),
                ))
            }
            Err(other) => return Err(other),
        };
        if load_reply.get("status").and_then(Value::as_str) == Some("failed") {
            return Err(bad(
                "timeline_load_failed",
                format!("load_state of the frame {loaded} checkpoint failed: {load_reply}"),
            ));
        }
        require_frozen(link, "after loading a checkpoint")?;

        let mut full_verified = Vec::new();
        let mut registers_verified = 0u64;
        let mut last_full: Option<(u64, StateDigest)> = None;
        let check = |link: &mut dyn EmulatorLink,
                     frame: u64,
                     full_verified: &mut Vec<u64>,
                     registers_verified: &mut u64,
                     last_full: &mut Option<(u64, StateDigest)>|
         -> Result<Option<Value>, LinkError> {
            match self.witness(frame) {
                Witness::Full(expected) => {
                    let observed = state_digest(link)?;
                    if &observed != expected {
                        return Ok(Some(divergence(
                            frame,
                            loaded,
                            "full_digest",
                            json!({
                                "registers_differ": expected.registers_sha256 != observed.registers_sha256,
                                "memory_differs": expected.memory_sha256 != observed.memory_sha256,
                                "expected_digest": expected.to_json(),
                                "observed_digest": observed.to_json(),
                            }),
                            &load_reply,
                        )));
                    }
                    full_verified.push(frame);
                    *last_full = Some((frame, observed));
                }
                Witness::Registers(expected) => {
                    let observed = registers_digest(link)?;
                    if observed != expected {
                        return Ok(Some(divergence(
                            frame,
                            loaded,
                            "registers",
                            json!({
                                "registers_differ": true,
                                "expected_registers_sha256": expected,
                                "observed_registers_sha256": observed,
                            }),
                            &load_reply,
                        )));
                    }
                    *registers_verified += 1;
                }
            }
            Ok(None)
        };

        let mut run = |link: &mut dyn EmulatorLink| -> Result<Option<Value>, LinkError> {
            if let Some(diverged) = check(
                link,
                loaded,
                &mut full_verified,
                &mut registers_verified,
                &mut last_full,
            )? {
                return Ok(Some(diverged));
            }
            let mut held: Option<&InputRow> = None;
            for frame in loaded..target {
                let row = &self.frames[frame as usize].input;
                if held != Some(row) {
                    apply_row(link, row)?;
                    held = Some(row);
                }
                step_one_frame(link, frame)?;
                if let Some(diverged) = check(
                    link,
                    frame + 1,
                    &mut full_verified,
                    &mut registers_verified,
                    &mut last_full,
                )? {
                    return Ok(Some(diverged));
                }
            }
            Ok(None)
        };
        let outcome = run(link);
        let release = release_input(link);
        match outcome {
            Ok(Some(diverged)) => return Ok(diverged),
            Ok(None) => {}
            Err(error) => {
                return Err(bad(
                    "timeline_interrupted",
                    format!(
                        "seek to frame {target} stopped: {error}; the timeline position is unknown"
                    ),
                ))
            }
        }
        release?;
        let mut digests = full_verified.len() as u64;
        let digest = match last_full {
            Some((frame, digest)) if frame == target => digest,
            _ => {
                digests += 1;
                state_digest(link)?
            }
        };
        let emulator_frame = require_frozen(link, "after seeking")?;
        self.cursor = Some((target, digest.clone()));
        Ok(json!({
            "status": "completed",
            "state": "frozen",
            "frame": target,
            "recorded_frames": end,
            "checkpoint_used": loaded,
            "frames_rerun": target - loaded,
            "verified": {
                "full_digest_frames": full_verified,
                "register_witness_frames": registers_verified,
                "target_has_recorded_full_digest": self.observed.contains_key(&target),
            },
            "digest": digest.to_json(),
            "emulator_frame": emulator_frame,
            "load": load_reply,
            "cost": {
                "loads": 1,
                "frames_stepped": target - loaded,
                "full_digests": digests,
                "host_ms_informational": started.elapsed().as_millis() as u64,
            },
            "frame_numbering": FRAME_NUMBERING,
        }))
    }

    /// Remove every checkpoint and the recorded movie.
    pub fn end(self) -> Value {
        let checkpoints = self.checkpoints.len();
        let bytes: u64 = self.checkpoints.values().map(|c| c.bytes).sum();
        let removed = match std::fs::remove_dir_all(&self.dir) {
            Ok(()) => Ok(()),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => Ok(()),
            Err(error) => Err(error.to_string()),
        };
        json!({
            "status": if removed.is_ok() { "completed" } else { "failed" },
            "ended": true,
            "recorded_frames": self.frames.len(),
            "checkpoints_removed": checkpoints,
            "bytes_removed": bytes,
            "session_dir": self.dir.display().to_string(),
            "removed": removed.is_ok(),
            "error": removed.err(),
        })
    }
}

fn divergence(frame: u64, loaded: u64, evidence: &str, detail: Value, load_reply: &Value) -> Value {
    let mut reply = json!({
        "status": "failed",
        "error": "timeline_divergence",
        "message": format!(
            "replay diverged from the recording at timeline frame {frame} (checkpoint {loaded} loaded, compared by {evidence}); the guest is frozen at frame {frame} in a state that differs from the recording"
        ),
        "diverged_at_frame": frame,
        "checkpoint_used": loaded,
        "evidence": evidence,
        "state": "frozen",
        "load": load_reply,
    });
    if let (Some(reply), Value::Object(detail)) = (reply.as_object_mut(), detail) {
        reply.extend(detail);
    }
    reply
}

#[cfg(test)]
#[path = "timeline_tests.rs"]
mod tests;
