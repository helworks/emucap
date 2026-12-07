// Host-side tests for emucap_frame_stream.h: real writer thread, real file and FIFO I/O.
#include "emucap_frame_stream.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

using emucap_frame_stream::FrameStream;

namespace {

int g_checks = 0;
void check(bool ok, const char* what) {
	++g_checks;
	if (!ok) {
		std::fprintf(stderr, "FAIL: %s\n", what);
		std::exit(1);
	}
}

// Liveness guard only: a hang aborts with an explicit error, it never decides a result.
void on_alarm(int) {
	const char msg[] = "FAIL: liveness guard: frame stream test did not finish (blocked push or writer)\n";
	(void)!write(2, msg, sizeof msg - 1);
	_exit(2);
}

void wait_written(const FrameStream& s, uint64_t n) {
	while (s.written() < n) std::this_thread::yield();
}

struct Frame {
	uint32_t magic, header, w, h, fmt, zero;
	uint64_t guest_frame, mono, real, dropped;
	std::vector<uint8_t> pixels;
};

std::vector<Frame> parse(const std::string& path) {
	std::vector<Frame> out;
	FILE* f = std::fopen(path.c_str(), "rb");
	check(f != nullptr, "stream output can be opened");
	for (;;) {
		uint8_t hdr[56];
		const size_t got = std::fread(hdr, 1, sizeof hdr, f);
		if (got == 0) break;
		check(got == sizeof hdr, "complete 56-byte header");
		Frame fr;
		std::memcpy(&fr.magic, hdr, 24);
		std::memcpy(&fr.guest_frame, hdr + 24, 32);
		const size_t bpp = fr.fmt == 1 ? 3 : 4;
		fr.pixels.resize((size_t)fr.w * fr.h * bpp);
		check(std::fread(fr.pixels.data(), 1, fr.pixels.size(), f) == fr.pixels.size(), "complete pixel payload");
		out.push_back(std::move(fr));
	}
	std::fclose(f);
	return out;
}

std::vector<uint8_t> pattern(size_t n, uint64_t seed) {
	std::vector<uint8_t> v(n);
	for (size_t i = 0; i < n; ++i) v[i] = (uint8_t)(seed * 31 + i * 7);
	return v;
}

void test_inert(const std::string& dir) {
	unsetenv("EMUCAP_FRAME_STREAM");
	{
		FrameStream s;
		check(!s.enabled(), "unset variable: stream disabled");
		s.stop();
		check(s.written() == 0 && s.dropped() == 0, "unset variable: no counts");
	}
	setenv("EMUCAP_FRAME_STREAM", "", 1);
	{
		FrameStream s;
		check(!s.enabled(), "empty variable: stream disabled");
	}
	unsetenv("EMUCAP_FRAME_STREAM");
	struct stat st;
	check(stat((dir + "/inert").c_str(), &st) != 0, "inert stream creates no file");
}

void test_ordered_file(const std::string& dir) {
	const std::string path = dir + "/frames.efs";
	setenv("EMUCAP_FRAME_STREAM", path.c_str(), 1);
	const int n = 24;
	const uint32_t w = 16, h = 12;
	{
		FrameStream s;  // configured through the environment, as the hosts do
		check(s.enabled(), "set variable: stream enabled");
		for (int i = 0; i < n; ++i) {
			if (i % 2 == 0) {
				const auto px = pattern((size_t)w * h * 3, i);
				s.push(px.data(), px.size(), nullptr, 0, w, h, 1, 100 + i);
			} else {
				// Two-part frame (top + bottom screen) as XRGB8888.
				const auto top = pattern((size_t)w * (h / 2) * 4, i);
				const auto bottom = pattern((size_t)w * (h / 2) * 4, i + 1000);
				s.push(top.data(), top.size(), bottom.data(), bottom.size(), w, h, 2, 100 + i);
			}
			wait_written(s, (uint64_t)i + 1);
		}
		s.stop();
		check(s.written() == (uint64_t)n, "every frame written");
		check(s.dropped() == 0, "no drops when the writer keeps up");
	}
	unsetenv("EMUCAP_FRAME_STREAM");
	const auto frames = parse(path);
	check(frames.size() == (size_t)n, "N frames parsed back");
	for (int i = 0; i < n; ++i) {
		const Frame& fr = frames[i];
		check(fr.magic == 0x31534645u, "EFS1 magic");
		check(fr.header == 56, "header_bytes is 56");
		check(fr.w == w && fr.h == h, "dimensions");
		check(fr.zero == 0, "reserved word is zero");
		check(fr.guest_frame == (uint64_t)(100 + i), "frames in push order");
		check(fr.dropped == 0, "dropped-before is zero");
		if (i % 2 == 0) {
			check(fr.fmt == 1 && fr.pixels == pattern((size_t)w * h * 3, i), "RGB24 payload bytes");
		} else {
			auto expect = pattern((size_t)w * (h / 2) * 4, i);
			const auto bottom = pattern((size_t)w * (h / 2) * 4, i + 1000);
			expect.insert(expect.end(), bottom.begin(), bottom.end());
			check(fr.fmt == 2 && fr.pixels == expect, "two-part XRGB8888 payload bytes");
		}
		if (i > 0) {
			check(fr.mono >= frames[i - 1].mono, "monotonic timestamps non-decreasing");
			check(fr.real > 0, "realtime timestamp present");
		}
	}
}

void test_full_queue_drops(const std::string& dir) {
	const std::string fifo = dir + "/frames.fifo";
	check(mkfifo(fifo.c_str(), 0600) == 0, "mkfifo");
	const uint32_t w = 8, h = 8;
	const auto px = pattern((size_t)w * h * 3, 7);
	FrameStream s(fifo.c_str());
	check(s.enabled(), "explicit path: stream enabled");
	// No reader yet: the writer thread is blocked opening the FIFO, so nothing drains.
	for (int i = 0; i < 20; ++i) s.push(px.data(), px.size(), nullptr, 0, w, h, 1, i);
	check(s.dropped() == 12, "a full queue drops and counts instead of blocking");
	check(s.written() == 0, "nothing written before a reader exists");
	std::vector<uint8_t> received;
	std::thread reader([&] {
		FILE* f = std::fopen(fifo.c_str(), "rb");
		if (!f) return;
		uint8_t buf[4096];
		size_t n;
		while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) received.insert(received.end(), buf, buf + n);
		std::fclose(f);
	});
	wait_written(s, 8);
	s.push(px.data(), px.size(), nullptr, 0, w, h, 1, 20);
	wait_written(s, 9);
	s.stop();
	reader.join();
	check(s.dropped() == 12 && s.written() == 9, "final counts after drain");
	const std::string copy = dir + "/fifo-copy.efs";
	FILE* f = std::fopen(copy.c_str(), "wb");
	check(f && std::fwrite(received.data(), 1, received.size(), f) == received.size(), "copy fifo bytes");
	std::fclose(f);
	const auto frames = parse(copy);
	check(frames.size() == 9, "8 queued frames plus one later frame");
	for (int i = 0; i < 8; ++i) {
		check(frames[i].guest_frame == (uint64_t)i, "queued frames keep order");
		check(frames[i].dropped == 0, "queued frames precede the drops");
	}
	check(frames[8].guest_frame == 20, "later frame arrives");
	check(frames[8].dropped == 12, "later frame reports the drops before it");
}

}  // namespace

int main() {
	std::signal(SIGALRM, on_alarm);
	alarm(120);
	char tmpl[] = "/tmp/emucap-frame-stream-test.XXXXXX";
	const char* dir = mkdtemp(tmpl);
	check(dir != nullptr, "mkdtemp");
	test_inert(dir);
	test_ordered_file(dir);
	test_full_queue_drops(dir);
	const std::string cleanup = std::string("rm -rf -- '") + dir + "'";
	(void)!std::system(cleanup.c_str());
	std::printf("frame stream: %d checks PASS\n", g_checks);
	return 0;
}
