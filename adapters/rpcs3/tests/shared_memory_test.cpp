// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef EMUCAP_SHARED_NATIVE_TEST
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "util/vm.hpp"
#endif
#include "emucap_rpcs3_shared_memory.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>
namespace s = emucap_rpcs3::shared_memory;
namespace {
unsigned checks = 0;
void check(bool value, const char* text) {
  ++checks;
  if (!value) { std::cerr << "FAIL: " << text << '\n'; std::exit(1); }
}
template<class T> struct Atomic {
  T value{}; T load() const { return value; }
  Atomic& operator=(T v) { value=v; return *this; }
};
struct Backing {
  std::vector<unsigned char> data;
  std::uint64_t info = 0;
  std::uint64_t size() const { return data.size(); }
  std::uint32_t flags() const { return 1; }
};
#ifndef EMUCAP_SHARED_NATIVE_TEST
struct Container {
  const std::uint32_t size, id;
  Atomic<std::uint32_t> used{};
  Container(std::uint32_t n, bool numbered) : size(n), id(numbered?0x3f000001:0xffffffff) {}
};
struct Memory {
  const std::uint32_t size, align;
  const std::uint64_t flags, key;
  const bool pshared;
  Container* const ct;
  Atomic<std::uint32_t> exists{}, counter{}, external_refs{};
  std::uint32_t system_handle = 0;
  struct Holder {
    std::shared_ptr<Backing> value;
    bool wrapper = false;
    const std::shared_ptr<Backing>* observe() const { return wrapper?&value:nullptr; }
  } shm;
  Memory(std::uint32_t n, std::uint32_t a, std::uint64_t f, std::uint64_t k, bool p, Container* c)
      : size(n),align(a),flags(f),key(k),pshared(p),ct(c) {}
};
#else
using Container = lv2_memory_container;
using Memory = lv2_memory;
// Compile every native field and backing branch even though the native runtime
// tests below construct only empty memory objects. No backing is fabricated.
[[maybe_unused]] bool native_backing_adapter(const Memory& memory, s::State& state, std::string& error) {
  return s::capture(0x08000100, memory,
    [](const utils::shm& backing, s::BackingState& out, std::string& why) {
      const auto* bytes = backing.get();
      if (!bytes) { why="backing has no existing read view"; return false; }
      std::uint64_t hash=14695981039346656037ull;
      for (std::uint64_t i=0;i<backing.size();++i) { hash^=bytes[i]; hash*=1099511628211ull; }
      out={0x08000100,backing.size(),hash}; return true;
    },state,error);
}
#endif
std::uint64_t word(const s::State& state, const char* key) {
  for (const auto& [name,value] : state.words) if (name==key) return value;
  std::cerr<<"missing "<<key<<'\n';std::abort();
}
bool equal(const s::State& a, const s::State& b) { return a.guest_id==b.guest_id && a.words==b.words; }
void run() {
  Container container(4096,false);
  container.used=256;
  Memory memory(64,64,0x200,0x8006010000000010ull,true,&container);
  memory.exists=2;memory.counter=3;memory.external_refs=4;memory.system_handle=0x08000100;
  unsigned reads=0;
  auto reader=[&](const auto&,s::BackingState&,std::string&) { ++reads;return false; };
  std::string error;
  s::State initial,repeat;
  check(s::capture(0x08000100,memory,reader,initial,error)&&error.empty(),"empty native backing captured");
  check(reads==0 && word(initial,"backing.present")==0,"absent backing never invokes reader");
  check(word(initial,"container.present")==1 && word(initial,"container.id")==0xffffffff &&
        word(initial,"container.used")==256 && word(initial,"external_refs")==4,
        "global container is distinct from null and all counters retained");
  check(s::capture(0x08000100,memory,reader,repeat,error)&&equal(initial,repeat),"repeat capture leaves state unchanged");
  container.used=257;
  check(s::capture(0x08000100,memory,reader,repeat,error)&&!equal(initial,repeat),"container accounting affects witness");
  s::State container_state;
  check(s::capture_container(container,container_state,error) && container_state.guest_id==0xffffffff &&
        word(container_state,"used")==257,"container has independent typed capture");
  Memory system(64,64,0x200,9,true,nullptr);
  check(s::capture(0x08000200,system,reader,repeat,error)&&word(repeat,"container.present")==0,
        "null system container is explicit");
  repeat=initial;
  check(!s::capture(0,memory,reader,repeat,error)&&equal(repeat,initial),"zero memory ID rejected atomically");
#ifndef EMUCAP_SHARED_NATIVE_TEST
  memory.shm.wrapper=true;
  check(!s::capture(0x08000100,memory,reader,repeat,error)&&equal(repeat,initial),"empty native holder rejected");
  memory.shm.value=std::make_shared<Backing>();
  memory.shm.value->data.assign(64,0xa5);
  memory.shm.value->info=2;
  auto full_reader=[&](const Backing& backing,s::BackingState& out,std::string&) {
    ++reads;
    std::uint64_t hash=14695981039346656037ull;
    for (auto byte:backing.data) {hash^=byte;hash*=1099511628211ull;}
    out={0x08000100,backing.size(),hash};return true;
  };
  s::State backed;
  check(s::capture(0x08000100,memory,full_reader,backed,error),"full backing accepted after exact read");
  check(word(backed,"backing.present")==1 && word(backed,"backing.bytes")==64 &&
        word(backed,"backing.logical_id")==0x08000100 && word(backed,"backing.info")==2,
        "backing identity size and native mapping count retained");
  auto relocated=std::make_shared<Backing>(*memory.shm.value);
  memory.shm.value=relocated;
  check(s::capture(0x08000100,memory,full_reader,repeat,error)&&equal(backed,repeat),"host backing relocation does not change witness");
  relocated->data[63]^=1;
  check(s::capture(0x08000100,memory,full_reader,repeat,error)&&!equal(backed,repeat),"last backing byte perturbation detected");
  repeat=backed;
  check(!s::capture(0x08000100,memory,reader,repeat,error)&&equal(backed,repeat),"unobservable backing fails without partial state");
  auto short_reader=[](const auto&,s::BackingState& out,std::string&) {out={1,63,0};return true;};
  check(!s::capture(0x08000100,memory,short_reader,repeat,error)&&equal(backed,repeat),"partial backing read cannot certify memory");
  auto no_identity=[](const auto&,s::BackingState& out,std::string&) {out={0,64,0};return true;};
  check(!s::capture(0x08000100,memory,no_identity,repeat,error),"unknown backing alias identity rejected");
#endif
}
}
int main(){run();std::cout<<"rpcs3_shared_memory: "<<checks<<" checks PASS\n";}
