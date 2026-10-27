// Exercise the actual OSContext decoder with asymmetric register values and raw FP bits.
#include "emucap_cemu_cpu.h"
#include <cassert>
#include <cstdio>

struct Context {
  uint32_t gpr[32]{}, cr{}, lr{}, ctr{}, xer{}, srr0{}, upir{};
  struct { uint32_t fpscr{}; } fpscr;
  uint64_t fp_ps0[32]{}, fp_ps1[32]{};
  uint32_t gqr[8]{};
};

int main() {
  Context c;
  c.srr0 = 0x02012340;
  c.gpr[1] = 0x78563412; // OSContext GPRs and LR use byte-swapped storage.
  c.gpr[31] = 0xefcdab89;
  c.lr = 0x40302010;
  c.cr = 0x81234567;
  c.xer = 0xe1234567;
  c.ctr = 0x12345678;
  c.upir = 2;
  c.fpscr.fpscr = 0xfedcba98;
  c.fp_ps0[0] = 0x7ff0123456789abcULL; // preserve signaling NaN payload, no float conversion
  c.fp_ps1[31] = 0x8000000000000000ULL; // negative zero
  c.gqr[7] = 0x00070007;
  auto regs = emucap_cemu_cpu::decode_context(c);
  auto get = [&](const char* name) {
    for (const auto& r : regs) if (r.first == name) return r.second;
    assert(false && "missing register"); return uint64_t(0);
  };
  assert(get("pc") == c.srr0);
  assert(get("r1") == 0x12345678);
  assert(get("r31") == 0x89abcdef);
  assert(get("lr") == 0x10203040);
  assert(get("cr") == c.cr && get("xer") == c.xer && get("ctr") == c.ctr);
  assert(get("upir") == 2 && get("fpscr") == 0xfedcba98);
  assert(get("f0") == 0x7ff0123456789abcULL);
  assert(get("ps1_31") == 0x8000000000000000ULL);
  assert(get("gqr7") == 0x00070007);
  assert(regs.size() == 111);
  const auto digest = emucap_cemu_cpu::digest(regs);
  auto changed = regs;
  changed[0].second ^= 1;
  assert(emucap_cemu_cpu::digest(changed) != digest);
  changed = regs;
  changed[0].first += "x";
  assert(emucap_cemu_cpu::digest(changed) != digest);
  changed = regs;
  changed.emplace_back("cycles", 1234);
  assert(emucap_cemu_cpu::digest(changed) != digest);
  c.gpr[1] = 0;
  assert(get("r1") == 0x12345678); // the published bank is a value snapshot
  std::puts("emucap_cemu_cpu_test: ok");
}
