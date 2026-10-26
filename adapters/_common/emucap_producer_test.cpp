// Host test for the producer kit's advance rules: a step ends only at its n-th emulated frame and
// a self-paced advance is never given a host-time deadline.
//
// Built and run by test-producer.sh.

#define private public
#include "emucap_producer.h"
#undef private

#include <cstdio>
#include <cstdlib>
#include <string>
#include <stdexcept>
#include <vector>

using emucap_producer::Backend;
using emucap_producer::CpuState;
using emucap_producer::FrameImage;
using emucap_producer::Json;
using emucap_producer::Producer;
using emucap_producer::Region;

namespace {

int g_failures = 0;

void check(bool condition, const char* what) {
	if (!condition) {
		std::fprintf(stderr, "FAIL: %s\n", what);
		g_failures++;
	}
}

class FakeBackend : public Backend {
public:
	explicit FakeBackend(bool self_paced) : self_paced_(self_paced) {}
	std::string system() const override { return "test"; }
	std::string adapter() const override { return "fake"; }
	std::string build() const override { return "test"; }
	std::string content_path() const override { return ""; }
	std::vector<Region>& regions() override { return regions_; }
	std::vector<std::string> button_names() const override { return {"a"}; }
	void set_buttons(uint64_t) override {}
	void cpu_state(std::vector<CpuState>& out) override { out.clear(); }
	bool save_state(std::vector<uint8_t>&, std::string& error) override { error = "no"; return false; }
	bool load_state(const std::vector<uint8_t>&, std::string& error) override { error = "no"; return false; }
	bool capture(FrameImage&, std::string& error) override { error = "no"; return false; }
	bool self_paced() const override { return self_paced_; }
	uint64_t frame_count() const override { return frames_; }
	bool advance(uint64_t frames, int64_t deadline_ms, uint64_t& completed, std::string& error) override {
		deadlines_.push_back(deadline_ms);
		if (stop_after_ && frames > stop_after_) {
			frames_ += stop_after_;
			completed = stop_after_;
			error = "guest_exited";
			return false;
		}
		frames_ += frames;
		completed = frames;
		return true;
	}

	bool self_paced_;
	uint64_t frames_ = 0;
	uint64_t stop_after_ = 0;
	std::vector<int64_t> deadlines_;
	std::vector<Region> regions_;
};

Json parse(const std::string& line) {
	Json value;
	std::string error;
	if (!Json::parse(line, value, error)) {
		std::fprintf(stderr, "unparsable reply: %s (%s)\n", line.c_str(), error.c_str());
		std::exit(2);
	}
	return value;
}

uint64_t u64(const Json& value) {
	uint64_t out = 0;
	value.as_u64(out);
	return out;
}

void self_paced_advance_has_no_host_deadline() {
	FakeBackend backend(true);
	Producer producer(backend);
	const Json reply = parse(producer.handle_line_now(
		R"({"id":1,"method":"step","params":{"frames":5000}})"));
	const Json& result = reply.get("result");
	check(result.get("status").as_string() == "completed", "self-paced step completes");
	check(u64(result.get("count")) == 5000, "self-paced step runs every requested frame");
	check(backend.deadlines_.size() == 1, "one advance per step");
	check(!backend.deadlines_.empty() && backend.deadlines_[0] == emucap_producer::kNoHostDeadline,
		"advance receives no host deadline");
}

void self_paced_advance_reports_a_guest_stop_not_a_host_deadline() {
	FakeBackend backend(true);
	backend.stop_after_ = 7;
	Producer producer(backend);
	const Json reply = parse(producer.handle_line_now(
		R"({"id":2,"method":"step","params":{"frames":10}})"));
	const Json& result = reply.get("result");
	check(result.get("status").as_string() == "interrupted", "a guest stop interrupts the step");
	check(result.get("reason").as_string() == "guest_exited", "the reason is the backend's, not host_deadline");
	check(u64(result.get("count")) == 7, "the interrupted step reports the frames it ran");
}

void boundary_step_ends_only_at_its_last_frame() {
	FakeBackend backend(false);
	Producer producer(backend);
	// No transport: mark the producer started and quitting so park() returns right away.
	producer.started_ = true;
	producer.quit_ = true;
	const Json deferred = parse(producer.handle_line_now(
		R"({"id":3,"method":"step","params":{"frames":5000}})"));
	check(deferred.get("result").get("status").as_string() == "deferred", "a boundary step is deferred");
	auto job = producer.step_job_;
	check(job != nullptr, "the step is pending");
	if (!job) return;
	for (int i = 0; i < 4999; i++) producer.boundary();
	check(producer.step_job_ == job && !job->done, "the step is still running before its last frame");
	producer.boundary();
	check(job->done, "the step completes at its last frame");
	const Json reply = parse(job->reply);
	const Json& result = reply.get("result");
	check(result.get("status").as_string() == "completed", "a boundary step completes");
	check(u64(result.get("count")) == 5000, "a boundary step runs every requested frame");
	check(!result.has("reason"), "a completed step carries no interruption reason");
}


// These tests fail if startup advertises a frozen guest before the backend has
// loaded and acknowledged its halt, or if shutdown leaves a thread behind.
class StartupBackend : public FakeBackend {
public:
	StartupBackend() : FakeBackend(true) {}
	bool wait_until_ready(std::string& error) override {
		std::unique_lock<std::mutex> lock(mutex);
		waiting_for_boot = true;
		cv.notify_all();
		cv.wait(lock, [&] { return boot_done || cancelled; });
		if (cancelled) { error = "startup cancelled"; return false; }
		if (!boot_ok) { error = "fixture boot failed"; return false; }
		return true;
	}
	void halt() override {
		std::unique_lock<std::mutex> lock(mutex);
		halting = true;
		cv.notify_all();
		cv.wait(lock, [&] { return halt_ack || cancelled; });
		if (cancelled) throw std::runtime_error("startup cancelled");
		if (fail_halt) throw std::runtime_error("fixture halt failed");
	}
	void cancel_pending() override {
		std::lock_guard<std::mutex> lock(mutex);
		cancelled = true;
		cv.notify_all();
	}
	void await_boot_waiter() {
		std::unique_lock<std::mutex> lock(mutex);
		cv.wait(lock, [&] { return waiting_for_boot; });
	}
	void complete_boot(bool success) {
		std::lock_guard<std::mutex> lock(mutex);
		boot_ok = success;
		boot_done = true;
		cv.notify_all();
	}
	void await_halt() {
		std::unique_lock<std::mutex> lock(mutex);
		cv.wait(lock, [&] { return halting; });
	}
	void acknowledge_halt() {
		std::lock_guard<std::mutex> lock(mutex);
		halt_ack = true;
		cv.notify_all();
	}
	std::mutex mutex;
	std::condition_variable cv;
	bool waiting_for_boot = false, boot_done = false, boot_ok = false;
	bool halting = false, halt_ack = false, cancelled = false, fail_halt = false;
};

class ManagedEnvironment {
public:
	ManagedEnvironment() {
		for (const auto& item : values) {
			const char* old = std::getenv(item.first.c_str());
			previous.push_back({item.first, old ? old : ""});
			present.push_back(old != nullptr);
			set(item.first, item.second);
		}
	}
	~ManagedEnvironment() {
		for (size_t i = 0; i < previous.size(); ++i) {
			if (present[i]) set(previous[i].first, previous[i].second);
			else {
#ifdef _WIN32
				_putenv_s(previous[i].first.c_str(), "");
#else
				unsetenv(previous[i].first.c_str());
#endif
			}
		}
	}
private:
	static void set(const std::string& name, const std::string& value) {
#ifdef _WIN32
		_putenv_s(name.c_str(), value.c_str());
#else
		setenv(name.c_str(), value.c_str(), 1);
#endif
	}
	std::vector<std::pair<std::string, std::string>> values = {
		{"EMUCAP_PORT", "1"}, {"EMUCAP_SESSION_TOKEN", "fixture-key"},
		{"EMUCAP_LAUNCH_ID", "fixture-launch"}, {"EMUCAP_START_FROZEN", "1"},
		{"EMUCAP_PRODUCER_HANDOFF", ""}
	};
	std::vector<std::pair<std::string, std::string>> previous;
	std::vector<bool> present;
};

void await_startup(Producer& producer) {
	std::unique_lock<std::mutex> lock(producer.startup_mutex_);
	producer.startup_cv_.wait(lock, [&] { return producer.startup_done_; });
}

void self_paced_start_publishes_frozen_only_after_halt_acknowledgement() {
	ManagedEnvironment environment;
	StartupBackend backend;
	Producer producer(backend);
	check(producer.start(), "managed self-paced start is asynchronous");
	backend.await_boot_waiter();
	check(!producer.frozen(), "initial stopped guest is not a confirmed frozen stop");
	auto reply = parse(producer.handle_line_now(R"({"id":10,"method":"status"})"));
	check(!reply.get("ok").as_bool(), "status cannot advertise readiness before boot");
	backend.complete_boot(true);
	backend.await_halt();
	reply = parse(producer.handle_line_now(R"({"id":11,"method":"hello"})"));
	check(!reply.get("ok").as_bool(), "hello waits for halt acknowledgement too");
	backend.acknowledge_halt();
	await_startup(producer);
	reply = parse(producer.handle_line_now(R"({"id":12,"method":"status"})"));
	check(reply.get("ok").as_bool(), "ready status succeeds");
	check(reply.get("result").get("state").as_string() == "frozen", "acknowledged halt is frozen");
	check(reply.get("result").get("boundary").as_string() == "pre_first_instruction", "initial boundary precedes guest execution");
	producer.stop();
}

void self_paced_boot_failure_is_an_error_not_a_frozen_stop() {
	ManagedEnvironment environment;
	StartupBackend backend;
	Producer producer(backend);
	producer.start();
	backend.await_boot_waiter();
	backend.complete_boot(false);
	await_startup(producer);
	const auto reply = parse(producer.handle_line_now(R"({"id":13,"method":"hello"})"));
	check(!reply.get("ok").as_bool(), "boot failure fails hello");
	check(reply.get("error").get("message").as_string() == "fixture boot failed", "boot failure is explicit");
	check(!producer.frozen(), "boot failure never confirms frozen");
	producer.stop();
}

void self_paced_halt_failure_is_an_error_not_readiness() {
	ManagedEnvironment environment;
	StartupBackend backend;
	backend.fail_halt = true;
	Producer producer(backend);
	producer.start();
	backend.await_boot_waiter();
	backend.complete_boot(true);
	backend.await_halt();
	backend.acknowledge_halt();
	await_startup(producer);
	const auto reply = parse(producer.handle_line_now(R"({"id":15,"method":"status"})"));
	check(!reply.get("ok").as_bool(), "failed halt cannot publish readiness");
	check(reply.get("error").get("message").as_string() == "fixture halt failed", "halt failure is explicit");
	check(!producer.frozen(), "failed halt is never frozen");
	producer.stop();
}

void status_during_pause_waits_for_quiescence() {
	StartupBackend backend;
	Producer producer(backend);
	auto job = std::make_shared<Producer::Job>();
	job->id = 16;
	job->method = "pause";
	job->params = Json::object();
	std::thread worker([&] { producer.execute(job); });
	backend.await_halt();
	const auto pending = parse(producer.handle_line_now(R"({"id":17,"method":"status"})"));
	check(pending.get("result").get("state").as_string() != "frozen", "pause intent cannot masquerade as a confirmed halt");
	// The guest can advance while the backend is still acknowledging pause.
	backend.frames_ = 7;
	backend.acknowledge_halt();
	worker.join();
	const auto completed = parse(job->reply);
	check(completed.get("ok").as_bool() && completed.get("result").get("state").as_string() == "frozen", "pause completes after backend acknowledgement");
	check(u64(completed.get("result").get("frame")) == 7, "pause reports the acknowledged frame, not its earlier request frame");
}

void self_paced_shutdown_cancels_boot_and_halt_without_late_threads() {
	ManagedEnvironment environment;
	for (bool during_halt : {false, true}) {
		for (int i = 0; i < 8; ++i) {
			StartupBackend backend;
			Producer producer(backend);
			producer.start();
			backend.await_boot_waiter();
			if (during_halt) { backend.complete_boot(true); backend.await_halt(); }
			std::thread first_stop([&] { producer.stop(); });
			std::thread second_stop([&] { producer.stop(); });
			first_stop.join();
			second_stop.join();
			check(!producer.transport_.joinable() && !producer.service_.joinable(), "stop joins every worker even during startup");
			check(!producer.connected(), "shutdown cannot publish a connection after cancellation");
			producer.stop();
		}
	}
}

void restored_input_override_survives_lifecycle_changes() {
	FakeBackend backend(true);
	Producer producer(backend);
	producer.restore_input_override(1);
	const auto reply = parse(producer.handle_line_now(R"({"id":14,"method":"status"})"));
	const auto& input = reply.get("result").get("input_override");
	check(input.get("engaged").as_bool() && u64(input.get("pressed_mask")) == 1, "restored held input remains observable");
}

}  // namespace

int main() {
	self_paced_start_publishes_frozen_only_after_halt_acknowledgement();
	self_paced_boot_failure_is_an_error_not_a_frozen_stop();
	self_paced_halt_failure_is_an_error_not_readiness();
	status_during_pause_waits_for_quiescence();
	self_paced_shutdown_cancels_boot_and_halt_without_late_threads();
	restored_input_override_survives_lifecycle_changes();
	self_paced_advance_has_no_host_deadline();
	self_paced_advance_reports_a_guest_stop_not_a_host_deadline();
	boundary_step_ends_only_at_its_last_frame();
	if (g_failures) {
		std::fprintf(stderr, "%d check(s) failed\n", g_failures);
		return 1;
	}
	std::printf("emucap_producer_test: ok\n");
	return 0;
}
