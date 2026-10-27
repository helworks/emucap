#include "emucap_rpcs3_cpu.h"
#include <array>
#include <cfenv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <type_traits>

using namespace emucap_rpcs3::cpu;
static void require(bool ok, const char* message) {
  if (!ok) { std::fprintf(stderr, "CPU capture regression: %s\n", message); std::exit(1); }
}
struct Vector {
  std::uint64_t _u64[2]{};
};
struct Packed {
  std::uint32_t value = 0;
  std::uint64_t padding = 0xfeedfacecafebeef;
  std::uint32_t pack() const { return value; }
};
struct Channel {
  std::uint32_t queued = 7;
  std::uint32_t pop() const { std::abort(); }
};
struct Ppu {
  std::uint64_t gpr[32]{};
  double fpr[32]{};
  Vector vr[32]{};
  Packed cr;
  struct { Packed bits; } fpscr;
  std::uint64_t lr = 0, ctr = 0;
  std::uint32_t cia = 0, vrsave = 0;
  struct { bool so = false, ov = false, ca = false; std::uint8_t cnt = 0; } xer;
  bool nj = false;
  Vector sat;
  const void* memory_base_addr = nullptr;
  Channel channel;
};
struct Spu {
  std::array<Vector, 128> gpr{};
  struct { std::uint32_t _u32[4]{}; } fpscr;
  std::uint32_t pc = 0, srr0 = 0;
  const void* memory_base_addr = nullptr;
  Channel channel;
};
static std::uint64_t value(const State& s, const std::string& key) {
  for (const auto& word : s.registers) if (word.first == key) return word.second;
  std::fprintf(stderr, "missing register: %s\n", key.c_str());
  std::exit(1);
}
static void unique_names(const State& s, std::size_t expected) {
  std::set<std::string> names;
  for (const auto& word : s.registers) require(names.insert(word.first).second, "duplicate register");
  require(names.size() == expected, "architecture register coverage");
}
static bool same(const State& a, const State& b) {
  return a.kind == b.kind && a.native_id == b.native_id && a.cpu_id == b.cpu_id &&
         a.registers == b.registers;
}

static void ppu_bits() {
  Ppu p;
  const std::uint64_t patterns[] = {
    0x7ff8000000001234ull, 0xfff8000056789abcull, 0x7ff0000000000042ull,
    0x8000000000000000ull, 0x0000000000000001ull, 0x3ff0000000000000ull,
    0x7ff0000000000000ull, 0xfff0000000000000ull
  };
  for (unsigned i = 0; i < 32; ++i) {
    p.gpr[i] = 0x9000000000000000ull | (i * 257ull);
    std::memcpy(&p.fpr[i], &patterns[i % 8], sizeof(double));
    p.vr[i]._u64[0] = 0xfedcba9876543200ull | i;
    p.vr[i]._u64[1] = 0x0123456789abcd00ull | (31u - i);
  }
  p.cr.value = 0xa596c3f0;
  p.fpscr.bits.value = 0xfedcba98;
  p.lr = 0xffff000012345678ull; p.ctr = 0x876543210000ffffull;
  p.cia = 0xfffffffcu; p.vrsave = 0xa5a55a5a;
  p.xer.so = true; p.xer.ov = false; p.xer.ca = true; p.xer.cnt = 0xef;
  p.nj = true;
  p.sat._u64[0] = 0x0011223344556677ull; p.sat._u64[1] = 0xffeeddccbbaa9988ull;
  const Ppu before = p;
  std::feclearexcept(FE_ALL_EXCEPT);
  const auto s = capture_ppu(0x0100002a, static_cast<const Ppu&>(p));
  require(!std::fetestexcept(FE_INVALID), "signaling NaN must not undergo FP conversion");
  require(s.cpu_id == "ppu:0100002a" && s.native_id == 0x0100002a, "stable PPU id");
  unique_names(s, 142);
  for (unsigned i = 0; i < 32; ++i) {
    require(value(s, "cpu.r" + std::to_string(i)) == p.gpr[i], "PPU GPR coverage");
    require(value(s, "cpu.f" + std::to_string(i) + ".bits") == patterns[i % 8], "raw FPR bits");
    require(value(s, "cpu.v" + std::to_string(i) + ".lo") == p.vr[i]._u64[0], "VR low half");
    require(value(s, "cpu.v" + std::to_string(i) + ".hi") == p.vr[i]._u64[1], "VR high half");
  }
  require(value(s, "cpu.cr") == 0xa596c3f0 && value(s, "cpu.fpscr") == 0xfedcba98,
          "CR and FPSCR use architectural pack, not storage/padding");
  require(value(s, "cpu.lr") == p.lr && value(s, "cpu.ctr") == p.ctr &&
          value(s, "cpu.pc") == 0xfffffffc, "LR CTR CIA");
  require(value(s, "cpu.xer.so") == 1 && value(s, "cpu.xer.ov") == 0 &&
          value(s, "cpu.xer.ca") == 1 && value(s, "cpu.xer.cnt") == 0xef, "all XER fields");
  require(value(s, "cpu.vrsave") == 0xa5a55a5a && value(s, "cpu.nj") == 1, "VRSAVE NJ");
  require(value(s, "cpu.sat.lo") == 0x0011223344556677ull &&
          value(s, "cpu.sat.hi") == 0xffeeddccbbaa9988ull, "SAT retains both raw halves");
  require(value(s, "thread.id") == 0x0100002a, "legacy thread.id word");
  require(std::memcmp(before.fpr, p.fpr, sizeof(p.fpr)) == 0 && p.channel.queued == 7,
          "capture cannot alter floating registers or consume channels");
  Ppu relocated = p;
  relocated.memory_base_addr = &relocated;
  relocated.cr.padding = 0; relocated.fpscr.bits.padding = 1; relocated.channel.queued = 999;
  require(same(s, capture_ppu(0x0100002a, static_cast<const Ppu&>(relocated))),
          "host addresses, padding and channel contents must not enter CPU witness");
  relocated.nj = false; relocated.xer.ov = true;
  const auto changed = capture_ppu(0x0100002a, static_cast<const Ppu&>(relocated));
  require(value(changed, "cpu.nj") == 0 && value(changed, "cpu.xer.ov") == 1,
          "control flags must reflect current native state");
}

static void spu_bits() {
  Spu p;
  for (unsigned i = 0; i < 128; ++i) {
    p.gpr[i]._u64[0] = 0x8000000000000000ull | (0x101ull * i);
    p.gpr[i]._u64[1] = 0x7ff8000000000000ull | (0x10001ull * (127u - i));
  }
  const std::uint32_t fpscr[] = {0xdeadbeef, 0x80000001, 0x76543210, 0xfedcba98};
  std::memcpy(p.fpscr._u32, fpscr, sizeof(fpscr));
  p.pc = 0x3fff3; p.srr0 = 0x81234567;
  const auto s = capture_spu(0x02000017, static_cast<const Spu&>(p));
  require(s.cpu_id == "spu:02000017" && s.native_id == 0x02000017, "stable SPU id");
  unique_names(s, 263);
  for (unsigned i = 0; i < 128; ++i) {
    require(value(s, "cpu.r" + std::to_string(i) + ".lo") == p.gpr[i]._u64[0], "SPU GPR low");
    require(value(s, "cpu.r" + std::to_string(i) + ".hi") == p.gpr[i]._u64[1], "SPU GPR high");
  }
  for (unsigned i = 0; i < 4; ++i)
    require(value(s, "cpu.fpscr." + std::to_string(i)) == fpscr[i], "all raw SPU FPSCR words");
  require(value(s, "cpu.pc") == 0x3fff3 && value(s, "cpu.srr0") == 0x81234567,
          "SPU PC and SRR0 must not be masked or aligned");
  require(value(s, "thread.id") == 0x02000017 && p.channel.queued == 7, "SPU id and no channel pop");
  p.memory_base_addr = &p; p.channel.queued = 999;
  require(same(s, capture_spu(0x02000017, static_cast<const Spu&>(p))), "SPU host metadata excluded");
  p.gpr[127]._u64[1] ^= 1;
  require(!same(s, capture_spu(0x02000017, static_cast<const Spu&>(p))), "last SPU GPR is witnessed");
}

static void stable_cpu_order() {
  const Ppu p;
  const Spu s;
  std::vector<State> a{capture_spu(0x0200000a, s), capture_ppu(0x01000010, p),
                       capture_ppu(0x01000002, p), capture_spu(0x01000002, s)};
  auto b = a;
  std::reverse(b.begin(), b.end());
  require(canonicalize(a) && canonicalize(b), "unique CPU set canonicalization");
  const char* expected[] = {"ppu:01000002", "ppu:01000010", "spu:01000002", "spu:0200000a"};
  for (unsigned i = 0; i < 4; ++i) {
    require(a[i].cpu_id == expected[i] && same(a[i], b[i]), "order independent of discovery/addresses");
  }
  const auto first = a[0].cpu_id;
  auto extended = a;
  extended.push_back(capture_ppu(0x01000001, p));
  require(canonicalize(extended) && extended[1].cpu_id == first,
          "adding a lower id must not rename an existing CPU");
  a.push_back(capture_ppu(0x01000002, p));
  require(!canonicalize(a), "duplicate native identity must be rejected, never silently dropped");
}

int main() {
  static_assert(std::is_same<Words, std::vector<std::pair<std::string, std::uint64_t>>>::value,
                "bridge-compatible word vector");
  ppu_bits(); spu_bits(); stable_cpu_order();
  std::puts("rpcs3_cpu_test: 3 cases passed (full PPU/SPU words, raw bits, stable identity/order)");
}
