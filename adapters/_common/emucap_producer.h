// emucap in-process producer kit for C++ emulators.
//
// An emulator that links this kit speaks emucap's control wire from inside its own process, the
// same way the PSoXide host does: a transport thread connects to the Control MCP listener named by
// EMUCAP_PORT, completes launch-bound producer authentication (emucap_front_auth.h), and hands every
// request to the emulator thread. The emulator thread runs requests only at frame boundaries, where
// guest state is consistent, so a read never observes a half-executed frame and an advance is
// never raced by free-running emulation.
//
// Integration contract for an emulator frontend:
//   1. Implement emucap_producer::Backend for the emulator.
//   2. Create a Producer, call start() once the machine is booted and before the first frame.
//   3. Call entry() once before the first emulated frame (the pre_first_instruction boundary;
//      parks there when EMUCAP_START_FROZEN=1), then boundary() after every emulated frame.
//      Both block while the guest is frozen and return when the emulator should run a frame.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace emucap_producer {

// ---- minimal JSON value -----------------------------------------------------------------------

class Json {
public:
	enum class Type { Null, Bool, Number, String, Array, Object };

	Json() = default;
	Json(std::nullptr_t) {}
	Json(bool value) : type_(Type::Bool), bool_(value) {}
	Json(int value) : type_(Type::Number), num_(value), int_(value), is_int_(true) {}
	Json(long value) : type_(Type::Number), num_((double)value), int_(value), is_int_(true) {}
	Json(long long value) : type_(Type::Number), num_((double)value), int_(value), is_int_(true) {}
	Json(unsigned value) : Json((unsigned long long)value) {}
	Json(unsigned long value) : Json((unsigned long long)value) {}
	Json(unsigned long long value)
		: type_(Type::Number), num_((double)value), uint_(value), is_uint_(true) {}
	Json(double value) : type_(Type::Number), num_(value) {}
	Json(const char* value) : type_(Type::String), str_(value ? value : "") {}
	Json(std::string value) : type_(Type::String), str_(std::move(value)) {}

	static Json array() { Json j; j.type_ = Type::Array; return j; }
	static Json object() { Json j; j.type_ = Type::Object; return j; }
	static Json strings(const std::vector<std::string>& values);

	Type type() const { return type_; }
	bool is_null() const { return type_ == Type::Null; }
	bool is_bool() const { return type_ == Type::Bool; }
	bool is_number() const { return type_ == Type::Number; }
	bool is_string() const { return type_ == Type::String; }
	bool is_array() const { return type_ == Type::Array; }
	bool is_object() const { return type_ == Type::Object; }

	bool as_bool() const { return bool_; }
	double as_double() const { return num_; }
	// Exact non-negative integer view of a number or hex/decimal string; false otherwise.
	bool as_u64(uint64_t& out) const;
	const std::string& as_string() const { return str_; }
	const std::vector<Json>& items() const { return arr_; }
	const std::vector<std::pair<std::string, Json>>& members() const { return obj_; }

	// Object access. get() returns a shared null for missing keys.
	const Json& get(const std::string& key) const;
	bool has(const std::string& key) const;
	Json& set(const std::string& key, Json value);
	Json& push(Json value);

	std::string dump() const;
	static bool parse(const std::string& text, Json& out, std::string& error);

private:
	void dump_to(std::string& out) const;

	Type type_ = Type::Null;
	bool bool_ = false;
	double num_ = 0;
	long long int_ = 0;
	unsigned long long uint_ = 0;
	bool is_int_ = false;
	bool is_uint_ = false;
	std::string str_;
	std::string raw_number_;
	std::vector<Json> arr_;
	std::vector<std::pair<std::string, Json>> obj_;

	friend class JsonParser;
};

// ---- helpers ----------------------------------------------------------------------------------

std::string hex_encode(const uint8_t* data, size_t size);
bool hex_decode(const std::string& text, std::vector<uint8_t>& out);
std::string base64_encode(const uint8_t* data, size_t size);
std::string sha1_hex(const uint8_t* data, size_t size);
std::string sha256_hex(const uint8_t* data, size_t size);
// Encode tightly packed RGB8 pixels as PNG (zlib deflate).
bool encode_png_rgb(const uint8_t* rgb, int width, int height, std::vector<uint8_t>& out);
bool read_file(const std::string& path, std::vector<uint8_t>& out, std::string& error);
bool write_file_atomic(const std::string& path, const std::vector<uint8_t>& data, std::string& error);

// ---- backend ----------------------------------------------------------------------------------

struct Region {
	std::string name;
	uint64_t size = 0;
	bool writable = true;
	// Side-effect-free reads usable at a frozen boundary by read_memory_batch.
	bool batch = true;
	std::function<bool(uint64_t address, uint8_t* out, size_t length)> read;
	std::function<bool(uint64_t address, const uint8_t* data, size_t length)> write;
};

struct FrameImage {
	int width = 0;
	int height = 0;
	std::vector<uint8_t> rgb;  // width * height * 3, row-major, top-down
};

struct CpuState {
	std::string cpu_id = "main";
	std::vector<std::string> aliases;
	std::vector<std::pair<std::string, uint64_t>> registers;  // "cpu.pc" -> value
};

class Backend;
class Producer;
struct InputStorage;
struct InputContext;

enum class InputPurpose { live, restore, legacy_restore };
enum class InputStatus { none, rejected, committed };
struct InputPointer {
	bool present = false, down = true;
	int x = 0, y = 0;
};
struct InputRequest {
	uint64_t mask = 0;
	InputPointer pointer;
};
// Process-local identities only; never serialized as guest data or proof.
struct InputTarget {
	const void* storage = nullptr;
	const Producer* producer = nullptr;
	const Backend* backend = nullptr;
	uint64_t session = 0;
};
struct InputReceipt {
	InputStatus status = InputStatus::none;
	InputPurpose purpose = InputPurpose::live;
	InputTarget target;
	uint64_t serial = 0;
	InputRequest request;
	bool engaged = false;
};
class InputCommit;
// Acquire only in the actual execution owner, after any boundary ACK/wait.
// The lease must remain on this thread and must not span waits, joins or
// callbacks that attempt start/stop/reentrant input. No Native gate is implied.
class InputWriter {
	friend class InputCommit;
	std::shared_ptr<InputContext> context_;
	std::unique_lock<std::mutex> lock_;
	std::thread::id owner_;
public:
	InputWriter() = default;
	~InputWriter();
	InputWriter(const InputWriter&) = delete;
	InputWriter& operator=(const InputWriter&) = delete;
	bool commit(InputReceipt&) noexcept;
};
class InputCommit {
	friend class Producer;
	std::shared_ptr<InputContext> context_;
	explicit InputCommit(std::shared_ptr<InputContext> context) : context_(std::move(context)) {}
	InputReceipt finish();
public:
	InputCommit() = default;
	InputTarget target() const noexcept;
	bool acquire(InputTarget expected, const InputRequest&, InputPurpose,
	             InputWriter&, std::string& error) const;
};

class Backend {
public:
	virtual ~Backend() = default;

	virtual std::string system() const = 0;   // emucap system id ("nds", "3ds", ...)
	virtual std::string adapter() const = 0;  // adapter id reported in hello/status
	virtual std::string build() const = 0;    // emucap revision @ upstream revision
	virtual std::string content_path() const = 0;

	virtual std::vector<Region>& regions() = 0;
	virtual std::vector<std::string> button_names() const = 0;  // bit i = button_names()[i]
	// Apply a held-button mask from the next emulated frame on (emulator thread).
	virtual void set_buttons(uint64_t mask) = 0;
	// Default preserves legacy pointer/buttons ordering; it does not guarantee
	// rollback of legacy device effects on exceptions. The default uses short
	// preflight/final leases and calls legacy virtuals WITHOUT a writer lease.
	// Deferred/strict owners override this, acquire after ACK on their execution
	// thread and call no arbitrary callback after the first journal/device effect.
	virtual bool input_transaction(const InputRequest&, InputCommit,
	                               InputReceipt&, std::string& error);
	// Actual compatibility ingress for restore_input_override. A strict backend
	// overrides this to REJECT before any Common store; the default preserves the
	// old Common-only update and supplies no Native boundary/admission proof.
	virtual bool legacy_restore_input(const InputRequest&, InputCommit,
	                                 InputReceipt&, std::string& error);
	// Pointer input (touch screens). Return false when unsupported.
	virtual bool set_pointer(bool /*down*/, int /*x*/, int /*y*/) { return false; }
	virtual bool has_pointer() const { return false; }

	virtual void cpu_state(std::vector<CpuState>& out) = 0;

	virtual bool supports_state() const { return true; }
	virtual bool save_state(std::vector<uint8_t>& out, std::string& error) = 0;
	virtual bool load_state(const std::vector<uint8_t>& data, std::string& error) = 0;

	// Last completed guest frame. Return false with an error when none exists.
	virtual bool capture(FrameImage& image, std::string& error) = 0;

	virtual bool supports_reset() const { return false; }
	virtual bool reset(std::string& error) { error = "reset is not supported"; return false; }

	// Contract exceptions this adapter activates (contracts/exceptions.json ids).
	virtual std::vector<std::string> active_exceptions() const { return {}; }
	// Extra fields merged into hello (capability notes, etc.).
	virtual void extend_hello(Json& /*hello*/) const {}
	// Whether entry() is a true pre-first-instruction boundary (start_frozen support).
	virtual bool controlled_start() const { return true; }
	// Multi-threaded emulators: stop and restart every guest execution thread. The producer
	// calls halt() before it parks the boundary thread for a frozen stop and unhalt() before it
	// lets the guest run again (resume or step). Single-threaded hosts leave both as no-ops.
	virtual void halt() {}
	virtual void unhalt() {}

	// Self-paced emulators own their frame loop (RPCS3): the producer serves requests on
	// its own service thread instead of at boundary() calls, halt()/unhalt() pause and resume the
	// guest, and advance() runs exactly `frames` frames from a halted guest and leaves it halted.
	// advance() must run to completion: it returns early only when the guest itself stopped (with
	// `completed` frames done and an error naming why). The producer always passes
	// kNoHostDeadline; the parameter is kept for source compatibility and must not be used to cut
	// an advance short on host time.
	virtual bool self_paced() const { return false; }
	// Service-thread startup: wait for an explicit boot result before any connection
	// can advertise the machine. Returning false publishes an emulator_error.
	virtual bool wait_until_ready(std::string& /*error*/) { return true; }
	// Thread-safe cancellation of backend waits; stop() calls this before joining.
	virtual void cancel_pending() {}
	virtual bool advance(uint64_t /*frames*/, int64_t /*deadline_ms*/, uint64_t& completed, std::string& error) {
		completed = 0;
		error = "advance is not implemented";
		return false;
	}
	virtual uint64_t frame_count() const { return 0; }

	// Savestates by deterministic re-execution (POSIX). A host whose guest is a pure function of
	// its inputs from a controlled start can implement load_state by restarting itself: when
	// restarts_to_load() is true, load_state validates the file, makes the Control connection
	// survive exec() and calls restart_for_load(), which must exec() a fresh emulator process with
	// the same pid (it returns only on failure). The new process re-runs the boot with the logged
	// inputs to the saved frame. It calls Producer::start() before replay to keep the pending call
	// alive on the connection in EMUCAP_PRODUCER_HANDOFF, then Producer::entry() at the saved frame.
	// The transport answers load_state only once entry() parks and serves the session from there.
	virtual bool restarts_to_load() const { return false; }
	virtual bool restart_for_load(const std::vector<uint8_t>& /*payload*/, uint64_t /*frame*/, std::string& error) {
		error = "restart_for_load is not implemented";
		return false;
	}
};

// Passed as advance()'s deadline: no host-time limit applies to an advance.
constexpr int64_t kNoHostDeadline = INT64_MAX;

// ---- producer ---------------------------------------------------------------------------------

class Producer {
public:
	explicit Producer(Backend& backend);
	~Producer();
	Producer(const Producer&) = delete;
	Producer& operator=(const Producer&) = delete;

	// Read EMUCAP_* and start the transport thread when a managed launch configured one.
	// Returns false when no Control endpoint is configured (the emulator then runs freely).
	bool start();
	void stop();

	// Frame-paced emulator thread: before its first frame, or after restart
	// replay validation. Parks here until the backend acknowledges its halt.
	void entry();
	// Emulator thread: after every emulated frame.
	void boundary();

	bool frozen() const { return frozen_.load(); }
	uint64_t frame() const { return frame_.load(); }
	bool quit_requested() const { return quit_.load(); }
	bool connected() const { return connected_.load(); }
	// True when this process was started by restart_for_load (EMUCAP_PRODUCER_HANDOFF was set).
	bool handoff_pending() const { return restoring_.load() || handoff_fd_ >= 0; }
	// The frame the handed-off load_state restores (0 without a handoff).
	uint64_t handoff_frame() const { return handoff_frame_; }
	// Restart replay failed (divergence, unreadable journal): answer the pending load_state on the
	// handed-over Control connection with an explicit error code and message instead of leaving
	// the caller with a dropped connection. Works before start() and while the transport serves
	// the handoff. Returns true once the error reply was sent; false without a pending handoff or
	// when the connection is gone. The caller still ends the process afterwards.
	bool fail_handoff(const std::string& kind, const std::string& message);
	// Restart replay reached the saved frame but the guest differs from the saved state (a replay
	// divergence): answer the pending load_state with this explicit error and keep the session. The
	// caller continues exactly as after a validated replay (restore_input_override, entry()); once
	// the guest is parked frozen at the restored frame the transport sends this error instead of the
	// completed reply and keeps serving the handed-over connection from that frozen state. Returns
	// false without a pending handoff.
	bool reject_handoff(const std::string& kind, const std::string& message);
	// Read EMUCAP_PRODUCER_HANDOFF without starting the transport (hosts call this before boot to
	// learn the frame to replay to). start() calls it too.
	void read_handoff();
	// Restart replay reached and validated its actual checkpoint. This does not
	// pause the backend: handoff success additionally waits for frozen + halt ack.
	// Self-paced backends call this after replay validation instead of entry().
	// A restored frame zero is not implicitly a pre-first-instruction boundary.
	bool notify_restore_validated();
	// Restart replay has already applied the backend's input at the restored boundary. Keep
	// the observable input override consistent before entry() or
	// notify_restore_validated() can complete the pending load.
	void restore_input_override(uint64_t mask);
	// Explicit restore ingress, available only during this Producer's actual
	// pending handoff phase. Caller applies Native replay under its own lease,
	// then acquires this context with InputPurpose::restore; it must not append
	// a new live event or call the public live-input ingress recursively.
	bool prepare_restore_input(uint64_t mask, InputCommit&, std::string& error);
	InputTarget input_target() const;

	// Run a request synchronously on the calling (emulator) thread. Used by tests and --stdio.
	std::string handle_line_now(const std::string& line);

private:
	struct Job {
		uint64_t id = 0;
		std::string method;
		Json params;
		std::mutex mutex;
		std::condition_variable done_cv;
		bool done = false;
		std::string reply;  // complete NDJSON line without newline
	};

	void transport_main();
	void service_main();
	void prepare_self_paced();
	bool serve_connection(int fd);
	void serve_handoff();
	std::string local_reply(uint64_t id, const std::string& method, const Json& params, bool& handled);
	void park();
	void execute(const std::shared_ptr<Job>& job);
	void finish(const std::shared_ptr<Job>& job, const std::string& reply);
	std::string ok(uint64_t id, const Json& result) const;
	std::string err(uint64_t id, const char* kind, const std::string& message) const;

	Json hello() const;
	Json status() const;
	Json rom_info();
	Json execution_limits() const;
	Json batch_capability();
	bool has_batch_window();

	// Emulator-thread method bodies; return a full reply line or empty when deferred.
	std::string run_job(const std::shared_ptr<Job>& job);
	void complete_step(const char* status, const char* reason);
	enum class RestoreTransition { checkpoint, frame_entry };
	enum class RestoreClose { rejected, already_validated, validated };
	RestoreClose close_restore_phase(RestoreTransition);

	Backend& backend_;
	std::thread transport_;
	std::thread service_;
	std::atomic<bool> quit_{false};
	std::atomic<bool> connected_{false};
	std::atomic<bool> frozen_{false};
	std::atomic<uint64_t> frame_{0};
	std::atomic<uint64_t> stop_epoch_{0};
	bool started_ = false;
	bool start_frozen_ = false;
	std::atomic<bool> at_entry_{false};
	std::vector<CpuState> cpu_targets_;

	std::string port_text_;
	uint16_t port_ = 0;
	std::string front_key_;
	std::string launch_id_;
	std::string name_;
	std::string content_;

	std::mutex queue_mutex_;
	std::condition_variable queue_cv_;
	std::deque<std::shared_ptr<Job>> queue_;

	// Deferred step (emulator thread only).
	std::shared_ptr<Job> step_job_;
	uint64_t step_requested_ = 0;
	uint64_t step_remaining_ = 0;
	uint64_t step_frame_before_ = 0;
	bool step_was_running_ = false;

	InputCommit make_input_commit(const InputRequest&, InputPurpose, std::string& error);
	std::shared_ptr<InputStorage> input_state_;
	// References preserve existing local reads; commit storage itself is retained
	// by InputCommit and never dereferences a destroyed Producer.
	std::atomic<uint64_t>& held_mask_;
	std::atomic<bool>& override_engaged_;
	std::atomic<bool> halted_{false};

	std::mutex stop_mutex_; // Serializes handle creation and concurrent shutdowns.
	std::mutex startup_mutex_;
	std::condition_variable startup_cv_;
	bool startup_done_ = false;
	std::string startup_error_;

	std::mutex rom_mutex_;
	bool rom_cached_ = false;
	Json rom_info_;

	// Connection handoff across a restart_for_load exec().
	std::atomic<int> conn_fd_{-1};
	bool handoff_read_ = false;
	std::atomic<bool> restoring_{false};
	std::atomic<bool> restore_validated_{false};
	int handoff_fd_ = -1;
	uint64_t handoff_id_ = 0;
	uint64_t handoff_frame_ = 0;
	uint64_t handoff_epoch_ = 0;
	uint64_t handoff_frame_before_ = 0;
	std::string handoff_sha256_;
	std::string handoff_path_;
	// Guarded by startup_mutex_: an explicit handoff failure and whether serve_handoff owns the fd.
	bool handoff_serving_ = false;
	bool handoff_failure_sent_ = false;
	std::string handoff_failure_kind_;
	std::string handoff_failure_message_;
	// Guarded by startup_mutex_: reject_handoff's error, sent once the restored guest is parked.
	std::string handoff_reject_kind_;
	std::string handoff_reject_message_;
};

}  // namespace emucap_producer
