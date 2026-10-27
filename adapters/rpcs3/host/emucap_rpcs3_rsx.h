// Pure RSX method-bank projection; this is a subset of a complete device witness.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <iterator>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace emucap_rpcs3::rsx {
// Caller must exclude every RSX/register writer at the same frozen boundary as
// CPU/RAM. FIFO, draw/push buffers, immediate vertex data, mappings, pending work
// and other devices need separate projections before the device domain is known.
// Constants are ALWAYS included, independent of native serialization versions,
// thread names, capture flags or the presence of a graphics frame.
template<class NativeState>
bool capture_method_bank(const NativeState& state,std::vector<uint32_t>& output,std::string& error) {
    std::vector<uint32_t> words;
    auto raw=[&](const auto& value) {
        using T=std::remove_cv_t<std::remove_reference_t<decltype(value)>>;
        static_assert(std::is_integral<T>::value && sizeof(T)==4,"RSX method words must retain all 32 bits");
        words.push_back(static_cast<uint32_t>(value));
    };
    auto count=[&](size_t size) {
        if(size>UINT32_MAX) return false;
        words.push_back(static_cast<uint32_t>(size)); return true;
    };
    words.push_back(1); // Fixed projection schema; no native struct bytes/padding.
    raw(state.latch);
    if(!count(std::size(state.registers))) { error="too many RSX method registers"; return false; }
    for(const auto& value:state.registers) raw(value);
    if(!count(std::size(state.transform_program))) { error="too many RSX transform program words"; return false; }
    for(const auto& value:state.transform_program) raw(value);
    if(!count(std::size(state.transform_constants))) { error="too many RSX transform constants"; return false; }
    words.push_back(4);
    for(const auto& row:state.transform_constants) {
        if(std::size(row)!=4) { error="invalid RSX transform constant width"; return false; }
        for(const auto& value:row) raw(value);
    }
    output=std::move(words); error.clear(); return true;
}
} // namespace emucap_rpcs3::rsx
