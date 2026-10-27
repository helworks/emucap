// Canonical register values from Cemu's saved OSContext, without host pointers or FP conversion.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace emucap_cemu_cpu {
using Registers = std::vector<std::pair<std::string, uint64_t>>;
// Field names and little-endian integer bytes, never struct padding or host pointers.
// Callers publish thread banks sorted by guest address and registers in decoder order.
inline uint64_t digest(const Registers& registers) {
	uint64_t h = 1469598103934665603ull;
	auto byte = [&](uint8_t v) { h = (h ^ v) * 1099511628211ull; };
	for (const auto& r : registers) {
		for (unsigned char c : r.first) byte(c);
		byte(0);
		for (unsigned i = 0; i < 8; ++i) byte(uint8_t(r.second >> (8 * i)));
	}
	return h;
}
inline uint32_t swap32(uint32_t v) {
	return (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
}
// Matches __OSThreadLoadContext: GPRs and LR are explicitly byte swapped; other
// fields are native values or endian wrappers. FP banks are exposed as raw bits.
template<class Context> Registers decode_context(const Context& c) {
	Registers out;
	out.emplace_back("pc", c.srr0);
	for (unsigned i = 0; i < 32; ++i) out.emplace_back("r" + std::to_string(i), swap32(c.gpr[i]));
	out.emplace_back("cr", c.cr);
	out.emplace_back("lr", swap32(c.lr));
	out.emplace_back("ctr", c.ctr);
	out.emplace_back("xer", c.xer);
	out.emplace_back("upir", uint32_t(c.upir));
	out.emplace_back("fpscr", uint32_t(c.fpscr.fpscr));
	for (unsigned i = 0; i < 32; ++i) {
		out.emplace_back("f" + std::to_string(i), uint64_t(c.fp_ps0[i]));
		out.emplace_back("ps1_" + std::to_string(i), uint64_t(c.fp_ps1[i]));
	}
	for (unsigned i = 0; i < 8; ++i) out.emplace_back("gqr" + std::to_string(i), c.gqr[i]);
	return out;
}
} // namespace emucap_cemu_cpu
