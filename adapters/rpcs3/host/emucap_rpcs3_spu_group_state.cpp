// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_spu_group_state.h"
#include <mutex>

namespace emucap_rpcs3::spu_group_state {
namespace {
struct Registry { std::mutex mutex; Reader reader=nullptr; bool ambiguous=false; };
Registry& registry() { static Registry instance; return instance; }
bool fail(std::string& error,const char* why) { error=why;return false; }
}
void register_reader(Reader reader) {
    auto& r=registry();std::lock_guard lock(r.mutex);
    if(!reader || (r.reader && r.reader!=reader)) { r.ambiguous=true;return; }
    r.reader=reader;
}
bool capture(const Frozen& frozen,std::uint64_t generation,Words& output,std::string& error) {
    if(!generation || !frozen || !frozen(generation)) return fail(error,"SPU group state requires retained same-generation native freeze/lifetimes");
    Reader reader;
    { auto& r=registry();std::lock_guard lock(r.mutex);
      if(r.ambiguous || !r.reader) return fail(error,"SPU group state exact native reader absent/ambiguous");
      reader=r.reader; }
    const auto view=reader();
    if(view.presence!=Presence::fxo_uninitialized && view.presence!=Presence::absent && view.presence!=Presence::present)
        return fail(error,"SPU group state unknown FXO lifecycle");
    Words words={{"spu_group_state.schema",1},
        {"spu_group_state.fxo_initialized",view.presence!=Presence::fxo_uninitialized},
        {"spu_group_state.present",view.presence==Presence::present}};
    if(view.presence==Presence::present)
        words.emplace_back("spu_group_state.state",static_cast<std::uint32_t>(view.state));
    if(!frozen(generation)) return fail(error,"SPU group state frozen generation/lifetimes changed during capture");
    output=std::move(words);error.clear();return true;
}
}
