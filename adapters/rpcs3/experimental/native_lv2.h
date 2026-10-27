// Native LV2 logical scheduling state. No native serializer or pointer hashing.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
class cpu_thread;
class ppu_thread;
namespace emucap_rpcs3::native_lv2 {
using Words = std::vector<std::pair<std::string, uint64_t>>;
class References {
public:
  explicit References(bool idm_locked = false) : locked_(idm_locked) {}
  void add(const cpu_thread&);
  bool cpu(const void*, uint32_t& id, bool require_ppu, std::string&) const;
  bool notification(const void*, uint32_t& kind, uint32_t& id, std::string&) const;
private:
  void load() const;
  struct Entry { const void* cpu; const void* state; uint32_t id; bool ppu; };
  bool locked_;
  mutable bool loaded_ = false;
  mutable std::vector<Entry> entries_;
};
using Getter = bool (*)(const References&, Words&, std::string&);
void install(Getter globals, Getter local);
void reserve(uint32_t id);
void publish_local(ppu_thread&);
void retire(uint32_t id);
// Called under the observer's IDM lifetime read lock and frozen generation.
bool capture(Words&, std::string&);
}
