// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include "main_module_projection.h"
#include <iostream>
#include <cstdlib>
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid(){return 1;} }
namespace mm = emucap_rpcs3::main_module;
namespace prx = emucap_rpcs3::prx;
int main() {
  unsigned count = 0;
  auto check = [&](bool ok) { if (!ok) { std::cerr << "main module check " << count << " failed\n"; std::exit(1); } ++count; };
  main_ppu_module<lv2_obj> m;
  std::array<unsigned char,4096> backing{};
  m.exists = 1; m.name = "main.elf"; m.path = "/native/main.elf";
  m.sha1[19] = 255; m.elf_entry = 0x10010; m.seg0_code_end = 0x10100;
  m.segs.push_back({0x10000,4096,1,5,128,backing.data()});
  m.addr_to_seg_index[0x10000] = 0;
  m.funcs.push_back({0x10010,0x18000,32,{{0x10010,16},{0x10020,16}}});
  m.relocs.push_back({0x10010,1,0x12000}); m.applied_patches.push_back(0x10020);
  m.excluded_funcs.push_back(0x10040); m.local_bounds = {0x10000,0x11000};
  m.attr = ppu_attr::known_size;
  prx::References refs; std::string error;
  check(refs.add_path(m.path,"vfs:/app_home/main.elf",error));
  check(refs.add_memory(backing.data(),0x10000,4096,error));
  mm::State initial, changed;
  check(mm::capture(std::as_const(m),refs,initial,error));
  auto perturb = [&](auto action, auto restore) {
    action(); check(mm::capture(std::as_const(m),refs,changed,error) && changed.words != initial.words); restore();
  };
  perturb([&]{++m.elf_entry;},[&]{--m.elf_entry;});
  perturb([&]{++m.seg0_code_end;},[&]{--m.seg0_code_end;});
  perturb([&]{m.sha1[19]^=1;},[&]{m.sha1[19]^=1;});
  perturb([&]{m.attr += ppu_attr::no_return;},[&]{m.attr -= ppu_attr::no_return;});
  perturb([&]{++m.funcs[0].toc;},[&]{--m.funcs[0].toc;});
  perturb([&]{++m.funcs[0].blocks[0x10010];},[&]{--m.funcs[0].blocks[0x10010];});
  perturb([&]{++m.relocs[0].data;},[&]{--m.relocs[0].data;});
  perturb([&]{++m.segs[0].flags;},[&]{--m.segs[0].flags;});
  perturb([&]{++m.applied_patches[0];},[&]{--m.applied_patches[0];});
  perturb([&]{++m.excluded_funcs[0];},[&]{--m.excluded_funcs[0];});
  m.cache = "/other/build/compiler-cache";
  check(mm::capture(m,refs,changed,error) && changed.words == initial.words);
  m.path = "/another/host/main.elf";
  check(!mm::capture(m,refs,changed,error));
  check(refs.add_path(m.path,"vfs:/app_home/main.elf",error));
  check(mm::capture(m,refs,changed,error) && changed.words == initial.words);
  auto before = changed.words;
  m.addr_to_seg_index[0x10000] = 50;
  check(!mm::capture(m,refs,changed,error) && changed.words == before);
  m.addr_to_seg_index[0x10000] = 0;
  int unknown; m.imports.emplace(0x10030,&unknown);
  check(!mm::capture(m,refs,changed,error) && changed.words == before);
  std::cout << "main PPU module " << count << " actual-native checks PASS\n";
}
