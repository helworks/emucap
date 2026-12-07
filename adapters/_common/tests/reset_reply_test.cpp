// The common reset reply states the frame counter it leaves behind: reset restarts the guest but
// the producer's frame counter is the host session's count and is not rewound.
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#define private public
#include "emucap_producer.h"
#undef private
#include <cstdio>
using namespace emucap_producer;

static int checks = 0, failures = 0;
static void check(bool value, const char* why) {
	++checks;
	if (!value) { ++failures; std::fprintf(stderr, "FAIL %s\n", why); }
}

struct ResetBackend : Backend {
	std::vector<Region> rs;
	int resets = 0;
	bool fail = false;
	std::string system() const override { return "test"; }
	std::string adapter() const override { return "reset"; }
	std::string build() const override { return "fixture"; }
	std::string content_path() const override { return {}; }
	std::vector<Region>& regions() override { return rs; }
	std::vector<std::string> button_names() const override { return {}; }
	void set_buttons(uint64_t) override {}
	void cpu_state(std::vector<CpuState>&) override {}
	bool save_state(std::vector<uint8_t>&, std::string&) override { return false; }
	bool load_state(const std::vector<uint8_t>&, std::string&) override { return false; }
	bool capture(FrameImage&, std::string&) override { return false; }
	bool supports_reset() const override { return true; }
	bool reset(std::string& error) override {
		++resets;
		if (fail) { error = "fixture reset failed"; return false; }
		return true;
	}
};

static Json run_reset(Producer& producer) {
	auto job = std::make_shared<Producer::Job>();
	job->id = 5; job->method = "reset"; job->params = Json::object();
	producer.execute(job);
	Json reply; std::string error;
	check(Json::parse(job->reply, reply, error), "reset reply is JSON");
	return reply;
}

int main() {
	{
		ResetBackend backend; Producer producer(backend);
		producer.frozen_ = true; producer.halted_ = true; producer.frame_ = 40;
		const Json reply = run_reset(producer);
		const Json& result = reply.get("result");
		check(reply.get("ok").as_bool() && backend.resets == 1, "reset reaches the backend once");
		check(result.get("reset").as_string() == "completed", "reset completed");
		uint64_t frame = 0;
		check(result.get("frame").as_u64(frame) && frame == 40, "reply reports the frame counter after reset");
		check(result.get("frame_counter").as_string() == "host_session", "reply names the counter's scope");
		check(result.get("frame_counter").as_string() == "host_session" && !result.get("frame_counter_rewound").as_bool()
			&& result.get("frame_counter_rewound").is_bool(), "reply states the counter was not rewound");
		check(producer.frame_.load() == 40, "frame counter value is unchanged by reset");
	}
	{
		ResetBackend backend; backend.fail = true; Producer producer(backend);
		producer.frozen_ = true; producer.halted_ = true; producer.frame_ = 7;
		const Json reply = run_reset(producer);
		check(!reply.get("ok").as_bool(), "a failed reset is an error");
		check(reply.get("error").get("message").as_string() == "fixture reset failed", "backend cause preserved");
	}
	std::printf("reset reply: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
