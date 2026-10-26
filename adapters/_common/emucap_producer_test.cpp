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

}  // namespace

int main() {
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
