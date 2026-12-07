// Optional frame stream shared by emulator hosts (EMUCAP_FRAME_STREAM=<file or FIFO>).
// Off and inert when the variable is unset or empty: no thread, no file, push() is never called.
//
// Every pushed frame is appended as a 56-byte little-endian header followed by the pixels:
//   "EFS1", u32 header_bytes=56, u32 width, u32 height, u32 format (1=RGB24, 2=XRGB8888 as u32
//   0x00RRGGBB), u32 0, u64 guest_frame, u64 CLOCK_MONOTONIC ns, u64 CLOCK_REALTIME ns,
//   u64 frames dropped before this one.
// The emulator thread only copies into a bounded queue (8 frames); a writer thread does all I/O
// (including opening a FIFO). A full queue drops the frame and counts it; guest timing is untouched.
#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace emucap_frame_stream {

constexpr uint32_t kMagic = 0x31534645u;  // "EFS1"
constexpr size_t kHeaderBytes = 56;
constexpr size_t kQueueFrames = 8;
constexpr uint32_t kFormatRgb24 = 1;
constexpr uint32_t kFormatXrgb8888 = 2;

class FrameStream {
public:
	FrameStream() : FrameStream(std::getenv("EMUCAP_FRAME_STREAM")) {}
	explicit FrameStream(const char* path) {
		if (!path || !path[0]) return;
		path_ = path;
		writer_ = std::thread([this] { run(); });
	}
	FrameStream(const FrameStream&) = delete;
	FrameStream& operator=(const FrameStream&) = delete;
	~FrameStream() { stop(); }

	bool enabled() const { return !path_.empty(); }

	// Emulator thread: copy one frame (a, optionally followed by b) into the queue, or drop it.
	void push(const void* a, size_t na, const void* b, size_t nb, uint32_t w, uint32_t h, uint32_t fmt, uint64_t frame) {
		uint64_t ns[2] = {
			(uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
			(uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count()};
		std::lock_guard<std::mutex> l(m_);
		if (q_.size() >= kQueueFrames) { dropped_++; return; }
		std::vector<uint8_t> v(kHeaderBytes + na + nb);
		uint32_t h32[6] = {kMagic, (uint32_t)kHeaderBytes, w, h, fmt, 0};
		uint64_t h64[4] = {frame, ns[0], ns[1], dropped_};
		std::memcpy(v.data(), h32, 24);
		std::memcpy(v.data() + 24, h64, 32);
		std::memcpy(v.data() + kHeaderBytes, a, na);
		if (nb) std::memcpy(v.data() + kHeaderBytes + na, b, nb);
		q_.push_back(std::move(v));
		cv_.notify_one();
	}

	// Drain the queue, close the output and report the counts. Idempotent.
	void stop() {
		if (!writer_.joinable()) return;
		{ std::lock_guard<std::mutex> l(m_); done_ = true; }
		cv_.notify_one();
		writer_.join();
		std::fprintf(stderr, "[emucap] frame stream: %llu written, %llu dropped\n", (unsigned long long)written_, (unsigned long long)dropped_);
	}

	uint64_t dropped() const { std::lock_guard<std::mutex> l(m_); return dropped_; }
	uint64_t written() const { std::lock_guard<std::mutex> l(m_); return written_; }

private:
	void run() {
		FILE* f = std::fopen(path_.c_str(), "wb");
		if (!f) std::fprintf(stderr, "[emucap] EMUCAP_FRAME_STREAM: cannot open %s\n", path_.c_str());
		for (;;) {
			std::vector<uint8_t> v;
			{
				std::unique_lock<std::mutex> l(m_);
				cv_.wait(l, [&] { return done_ || !q_.empty(); });
				if (q_.empty()) break;
				v = std::move(q_.front());
				q_.pop_front();
			}
			const bool ok = f && std::fwrite(v.data(), 1, v.size(), f) == v.size() && std::fflush(f) == 0;
			if (ok) { std::lock_guard<std::mutex> l(m_); written_++; }
		}
		if (f) std::fclose(f);
	}

	std::string path_;
	std::thread writer_;
	mutable std::mutex m_;
	std::condition_variable cv_;
	std::deque<std::vector<uint8_t>> q_;
	bool done_ = false;
	uint64_t dropped_ = 0, written_ = 0;
};

}  // namespace emucap_frame_stream
