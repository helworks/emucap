// Producer::fail_handoff: a restarted process that detects a replay divergence answers the pending
// load_state on the handed-over Control connection with an explicit error code and message.
#include <atomic>
#include <chrono>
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
#include <csignal>
#include <cstdio>
#include <cstring>
#include <sys/socket.h>
#include <unistd.h>
using namespace emucap_producer;

static int checks = 0, failures = 0;
static void check(bool value, const char* why) {
	++checks;
	if (!value) { ++failures; std::fprintf(stderr, "FAIL %s\n", why); }
}
static void on_alarm(int) {
	const char msg[] = "FAIL liveness guard: handoff failure test did not finish\n";
	(void)!write(2, msg, sizeof msg - 1);
	_exit(2);
}

struct TestBackend : Backend {
	std::vector<Region> rs;
	std::string system() const override { return "test"; }
	std::string adapter() const override { return "handoff-failure"; }
	std::string build() const override { return "fixture"; }
	std::string content_path() const override { return {}; }
	std::vector<Region>& regions() override { return rs; }
	std::vector<std::string> button_names() const override { return {}; }
	void set_buttons(uint64_t) override {}
	void cpu_state(std::vector<CpuState>&) override {}
	bool save_state(std::vector<uint8_t>&, std::string&) override { return false; }
	bool load_state(const std::vector<uint8_t>&, std::string&) override { return false; }
	bool capture(FrameImage&, std::string&) override { return false; }
};

// Read NDJSON lines until one is not a "working" progress reply.
static Json terminal_reply(int fd, int& working) {
	std::string buffer;
	working = 0;
	for (;;) {
		size_t newline;
		while ((newline = buffer.find('\n')) != std::string::npos) {
			const std::string line = buffer.substr(0, newline);
			buffer.erase(0, newline + 1);
			Json value; std::string error;
			if (!Json::parse(line, value, error)) { check(false, "reply line is JSON"); return Json(); }
			if (value.get("ok").as_bool() && value.get("result").get("status").as_string() == "working") { ++working; continue; }
			return value;
		}
		char chunk[512];
		const ssize_t n = ::read(fd, chunk, sizeof chunk);
		if (n <= 0) { check(false, "connection delivered a terminal reply before closing"); return Json(); }
		buffer.append(chunk, (size_t)n);
	}
}

static void expect_failure_reply(const Json& reply, const char* label) {
	check(!reply.get("ok").as_bool(), label);
	check(reply.get("id").as_double() == 42, "reply answers the pending load_state id");
	check(reply.get("error").get("kind").as_string() == "restore_diverged", "reply carries the adapter's error code");
	check(reply.get("error").get("message").as_string() == "guest memory digest 1 at frame 9, the savestate has 2",
		"reply carries the adapter's message");
}

static void pending_before_transport() {
	TestBackend backend; Producer producer(backend);
	int pair[2]; check(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
	producer.handoff_fd_ = pair[0]; producer.handoff_id_ = 42; producer.restoring_ = true;
	check(producer.handoff_pending(), "fixture has a pending handoff");
	check(producer.fail_handoff("restore_diverged", "guest memory digest 1 at frame 9, the savestate has 2"),
		"fail_handoff reports that the reply was sent");
	int working = 0;
	expect_failure_reply(terminal_reply(pair[1], working), "pending handoff fails explicitly");
	check(!producer.handoff_pending(), "the failed handoff is no longer pending");
	check(producer.fail_handoff("restore_diverged", "again"),
		"a repeated failure reports the reply already sent (and sends nothing more, checked below)");
	char probe;
	check(::read(pair[1], &probe, 1) == 0, "the handed-over connection is closed after the failure");
	::close(pair[1]);
}

static void while_serving() {
	TestBackend backend; Producer producer(backend);
	int pair[2]; check(::socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
	producer.handoff_fd_ = pair[0]; producer.handoff_id_ = 42; producer.restoring_ = true;
	std::thread transport([&] { producer.serve_handoff(); });
	int working = 0;
	// Wait for the first progress reply so the failure arrives while the transport serves it.
	{
		char chunk[256]; ssize_t n = ::recv(pair[1], chunk, sizeof chunk, MSG_PEEK);
		check(n > 0, "serving transport sends progress");
	}
	check(producer.fail_handoff("restore_diverged", "guest memory digest 1 at frame 9, the savestate has 2"),
		"fail_handoff reports that the serving transport sent the reply");
	expect_failure_reply(terminal_reply(pair[1], working), "served handoff fails explicitly");
	check(working >= 1, "progress replies preceded the failure");
	transport.join();
	check(!producer.connected(), "the transport released the failed connection");
	::close(pair[1]);
}

static void no_handoff() {
	TestBackend backend; Producer producer(backend);
	check(!producer.fail_handoff("restore_diverged", "nothing pending"), "without a handoff nothing is sent");
}

int main() {
	std::signal(SIGALRM, on_alarm);
	alarm(60);
	pending_before_transport();
	while_serving();
	no_handoff();
	std::printf("handoff failure: %d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
