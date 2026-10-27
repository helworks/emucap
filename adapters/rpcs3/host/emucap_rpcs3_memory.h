// Complete allocated guest-page observation. Call only after cooperative quiescence.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace emucap_rpcs3_memory {
inline constexpr size_t kPageBytes=4096;
inline constexpr uint32_t kGuestPages=1u<<20;

// flags(address) returns vm::get_addr_flags' {allocated, raw_flags}. The reader
// must use the actual backing RAM (RPCS3's g_sudo_addr mirror), including pages
// protected in the guest view. Never interpret an unreadable allocated page as
// absent. Each observer receives its address, original flags and every byte.
// A failed scan yields no valid witness: callers must discard partial output.
template<class Flags,class Reader,class Observer>
bool scan_allocated_ram(uint32_t pages,Flags flags,Reader read,Observer observe,std::string& error) {
    if(pages>kGuestPages) { error="RPC RAM scan exceeds the 32-bit guest address space"; return false; }
    std::array<uint8_t,kPageBytes> bytes{};
    for(uint32_t page=0;page<pages;++page) {
        const uint64_t address=uint64_t(page)*kPageBytes;
        const auto info=flags(address);
        if(!info.first) continue;
        if(!read(address,bytes.data(),bytes.size())) {
            error="cannot read allocated RPC guest page at "+std::to_string(address);
            return false;
        }
        if(!observe(address,uint8_t(info.second),bytes.data(),bytes.size())) {
            error="RPC RAM observer rejected page at "+std::to_string(address);
            return false;
        }
    }
    error.clear();
    return true;
}
} // namespace emucap_rpcs3_memory
