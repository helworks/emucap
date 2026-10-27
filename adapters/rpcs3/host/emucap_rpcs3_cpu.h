// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace emucap_rpcs3::cpu {
// Architectural CPU witness for RPCS3 pin 2d103407f8715a4feff64012bd2d195878965822.
// The caller must already hold a valid quiescent boundary for every captured CPU.
// These helpers only read const register state; they neither pause nor enumerate CPUs,
// pop channels, follow host pointers, or capture kernel/device/scheduler state.
// The bridge owns legacy first-PPU aliases (ppu0/main/cpu/ppu) after canonicalization.
using Words = std::vector<std::pair<std::string, std::uint64_t>>;
enum class Kind { ppu, spu };
struct State {
  Kind kind;
  std::uint32_t native_id;
  std::string cpu_id;
  Words registers;
};

namespace detail {
inline std::string stable_id(Kind kind, std::uint32_t id) {
  std::string result = kind == Kind::ppu ? "ppu:" : "spu:";
  constexpr char digits[] = "0123456789abcdef";
  for (int shift = 28; shift >= 0; shift -= 4)
    result += digits[(id >> shift) & 15u];
  return result;
}
template <typename T>
std::uint64_t bits64(const T& native) {
  static_assert(sizeof(T) == sizeof(std::uint64_t), "native FPR must be 64 bits");
  static_assert(std::is_trivially_copyable<T>::value, "native FPR requires a raw representation");
  std::uint64_t result;
  std::memcpy(&result, &native, sizeof(result));
  return result;
}
template <typename NativeVector>
void vector_words(Words& words, const std::string& name, const NativeVector& native) {
  // Native v128 indexing is endian-adjusted: _u64[0] is low, _u64[1] is high.
  // Read both explicitly rather than copying native SIMD storage or converting FP lanes.
  words.emplace_back(name + ".lo", native._u64[0]);
  words.emplace_back(name + ".hi", native._u64[1]);
}
inline bool before(const State& a, const State& b) {
  return a.kind != b.kind ? a.kind < b.kind : a.native_id < b.native_id;
}
} // namespace detail

template <typename NativePpu>
State capture_ppu(std::uint32_t id, const NativePpu& ppu) {
  State result{Kind::ppu, id, detail::stable_id(Kind::ppu, id), {}};
  auto& words = result.registers;
  words.reserve(142);
  for (unsigned i = 0; i < 32; ++i)
    words.emplace_back("cpu.r" + std::to_string(i), ppu.gpr[i]);
  for (unsigned i = 0; i < 32; ++i)
    words.emplace_back("cpu.f" + std::to_string(i) + ".bits", detail::bits64(ppu.fpr[i]));
  for (unsigned i = 0; i < 32; ++i)
    detail::vector_words(words, "cpu.v" + std::to_string(i), ppu.vr[i]);
  words.emplace_back("cpu.cr", ppu.cr.pack());
  words.emplace_back("cpu.fpscr", ppu.fpscr.bits.pack());
  words.emplace_back("cpu.lr", ppu.lr);
  words.emplace_back("cpu.ctr", ppu.ctr);
  words.emplace_back("cpu.pc", ppu.cia); // Preserve the existing CIA word name.
  words.emplace_back("cpu.xer.so", ppu.xer.so);
  words.emplace_back("cpu.xer.ov", ppu.xer.ov);
  words.emplace_back("cpu.xer.ca", ppu.xer.ca);
  words.emplace_back("cpu.xer.cnt", ppu.xer.cnt);
  words.emplace_back("cpu.vrsave", ppu.vrsave);
  words.emplace_back("cpu.nj", ppu.nj);
  detail::vector_words(words, "cpu.sat", ppu.sat);
  words.emplace_back("thread.id", id);
  return result;
}
template <typename NativeSpu>
State capture_spu(std::uint32_t id, const NativeSpu& spu) {
  State result{Kind::spu, id, detail::stable_id(Kind::spu, id), {}};
  auto& words = result.registers;
  words.reserve(263);
  for (unsigned i = 0; i < 128; ++i)
    detail::vector_words(words, "cpu.r" + std::to_string(i), spu.gpr[i]);
  // SPU_FPSCR exposes four native words. Preserve all bits, including unused bits;
  // do not pass through Write(), which applies architectural masks.
  for (unsigned i = 0; i < 4; ++i)
    words.emplace_back("cpu.fpscr." + std::to_string(i), spu.fpscr._u32[i]);
  words.emplace_back("cpu.pc", spu.pc);
  words.emplace_back("cpu.srr0", spu.srr0);
  words.emplace_back("thread.id", id);
  return result;
}

// PPU before SPU, then unsigned native ID. IDs do not depend on enumeration order
// or object addresses. Returns false for duplicate (kind, ID); none are discarded.
// On failure the vector remains sorted and must not be published as a valid witness.
inline bool canonicalize(std::vector<State>& states) {
  std::sort(states.begin(), states.end(), detail::before);
  for (std::size_t i = 1; i < states.size(); ++i)
    if (states[i - 1].kind == states[i].kind && states[i - 1].native_id == states[i].native_id)
      return false;
  return true;
}
} // namespace emucap_rpcs3::cpu
