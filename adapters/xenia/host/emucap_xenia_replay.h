// Xenia restart replay payload codec. SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace emucap_xenia_replay {
struct ReplayEvent {
	uint64_t frame = 0;
	uint8_t kind = 0;  // 0: XInput buttons, 1: physical write, 2: virtual write
	uint32_t value = 0;  // buttons, or the guest address of a write
	std::vector<uint8_t> data;
};

constexpr char kReplayMagic[8] = {'E', 'X', 'R', 'P', 'L', 'Y', '2', 0};

inline void put64(std::vector<uint8_t>& out, uint64_t v) { for (int i = 0; i < 8; i++) out.push_back((uint8_t)(v >> (8 * i))); }
inline void put32(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; i++) out.push_back((uint8_t)(v >> (8 * i))); }
inline bool get64(const std::vector<uint8_t>& in, size_t& at, uint64_t& v) {
	if (in.size() < at + 8) return false;
	v = 0;
	for (int i = 0; i < 8; i++) v |= (uint64_t)in[at + i] << (8 * i);
	at += 8;
	return true;
}
inline bool get32(const std::vector<uint8_t>& in, size_t& at, uint32_t& v) {
	if (in.size() < at + 4) return false;
	v = 0;
	for (int i = 0; i < 4; i++) v |= (uint32_t)in[at + i] << (8 * i);
	at += 4;
	return true;
}

inline std::vector<uint8_t> encode_log(uint64_t frame, uint64_t digest, const std::vector<ReplayEvent>& log) {
	std::vector<uint8_t> out(kReplayMagic, kReplayMagic + 8);
	put64(out, frame);
	put64(out, digest);
	put64(out, log.size());
	for (const auto& e : log) {
		put64(out, e.frame);
		out.push_back(e.kind);
		put32(out, e.value);
		put32(out, (uint32_t)e.data.size());
		out.insert(out.end(), e.data.begin(), e.data.end());
	}
	return out;
}

inline bool decode_log(const std::vector<uint8_t>& in, uint64_t& frame, uint64_t& digest, std::vector<ReplayEvent>& log, std::string& error) {
	if (in.size() < 8 || std::memcmp(in.data(), kReplayMagic, 8) != 0) { error = "not a Xenia replay savestate"; return false; }
	size_t at = 8;
	uint64_t count = 0;
	if (!get64(in, at, frame) || !get64(in, at, digest) || !get64(in, at, count)) { error = "truncated savestate header"; return false; }
	if (count > (in.size() - at) / 17) { error = "truncated savestate log"; return false; }
	log.clear();
	for (uint64_t i = 0; i < count; i++) {
		ReplayEvent e;
		uint32_t size = 0;
		if (!get64(in, at, e.frame) || in.size() < at + 1) { error = "truncated savestate log"; return false; }
		e.kind = in[at++];
		if (!get32(in, at, e.value) || !get32(in, at, size) || size > in.size() - at) { error = "truncated savestate log"; return false; }
		if (e.frame > frame) { error = "savestate log has inputs after its frame"; return false; }
		if (!log.empty() && e.frame < log.back().frame) { error = "savestate log frames are out of order"; return false; }
		if (e.kind == 0) {
			if (size != 0 || (e.value & ~0xF7FFu) != 0) { error = "invalid savestate buttons"; return false; }
		} else if (e.kind == 1 || e.kind == 2) {
			const uint64_t limit = e.kind == 1 ? (512ull << 20) : (1ull << 32);
			if (size == 0 || uint64_t(e.value) + size > limit) { error = "invalid savestate memory write"; return false; }
		} else {
			error = "unknown savestate log event";
			return false;
		}
		e.data.assign(in.begin() + (long)at, in.begin() + (long)(at + size));
		at += size;
		log.push_back(std::move(e));
	}
	if (at != in.size()) { error = "trailing savestate log bytes"; return false; }
	return true;
}

}  // namespace emucap_xenia_replay
