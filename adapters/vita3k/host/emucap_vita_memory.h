// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace emucap_vita {
// Vita3K's allocation validator accepts its allocated PROT_NONE guard and takes a
// 32-bit exclusive end. Reject both the guard and end-address wrap before calling it.
template<class Validator>
bool valid_ram_range(uint64_t address,uint64_t size,uint64_t null_guard,Validator allocated) {
    return size && address>=null_guard && address<=UINT32_MAX &&
        size<=UINT32_MAX-address && allocated(uint32_t(address),uint32_t(address+size));
}
// Vita3K reserves the host's entire first page as allocated PROT_NONE. The allocation table
// uses 4-KiB guest pages, even when the host has larger pages. Hash only accessible guest RAM.
template<class Allocation,class Visitor>
void allocated_ram(const Allocation* table,size_t count,size_t guest_page,size_t null_guard,Visitor visit) {
    for(size_t p=0;p<count;++p) {
        const auto &a=table[p];
        if(!a.allocated) continue;
        if(!a.size || a.size>count-p) throw std::runtime_error("invalid Vita3K allocation table");
        const uint64_t begin=uint64_t(p)*guest_page, end=uint64_t(p+a.size)*guest_page;
        const uint64_t accessible=std::max<uint64_t>(begin,null_guard);
        if(accessible<end) visit(accessible,end-accessible);
        p+=a.size-1;
    }
}
// Fixed batch windows of the guest address space, declared by the operator for the running
// title (EMUCAP_VITA3K_BATCH_WINDOWS="base+size[,base+size...]", numbers in C notation).
// Windows are 4-KiB aligned, non-empty, above the null guard, below 4 GiB and disjoint; they
// are returned sorted by base. Any malformed item rejects the whole declaration (no windows),
// so a typo can never silently shrink what the digest covers.
struct Window { uint32_t base=0, size=0; };
inline bool parse_windows(const char* spec,uint64_t null_guard,std::vector<Window>& out,std::string& error) {
    out.clear(); error.clear();
    if(!spec || !*spec) return true;
    constexpr uint64_t page=4096, limit=uint64_t(1)<<32;
    std::vector<Window> windows;
    std::string text(spec);
    size_t at=0;
    while(at<=text.size()) {
        const size_t comma=std::min(text.find(',',at),text.size());
        const std::string item=text.substr(at,comma-at);
        const size_t plus=item.find('+');
        auto number=[](const std::string& s,uint64_t& v) {
            if(s.empty() || s.find_first_of("+- \t")!=std::string::npos) return false;
            char* end=nullptr; errno=0;
            const unsigned long long parsed=std::strtoull(s.c_str(),&end,0);
            if(errno || !end || *end) return false;
            v=parsed; return true;
        };
        uint64_t base=0,size=0;
        if(plus==std::string::npos || !number(item.substr(0,plus),base) || !number(item.substr(plus+1),size)) {
            error="window '"+item+"' is not base+size"; return false;
        }
        if(!size || base%page || size%page) { error="window '"+item+"' is empty or not 4-KiB aligned"; return false; }
        if(base<null_guard) { error="window '"+item+"' overlaps the null guard"; return false; }
        if(base>=limit || size>limit-base) { error="window '"+item+"' exceeds the 32-bit guest address space"; return false; }
        windows.push_back({uint32_t(base),uint32_t(size)});
        at=comma+1;
    }
    std::sort(windows.begin(),windows.end(),[](const Window& a,const Window& b) { return a.base<b.base; });
    for(size_t i=1;i<windows.size();++i)
        if(uint64_t(windows[i-1].base)+windows[i-1].size>windows[i].base) { error="windows overlap"; return false; }
    out=std::move(windows);
    return true;
}
// Read [base+offset, base+offset+length) of a window, one 4-KiB guest page at a time (a page
// table may redirect single pages). The whole span must be allocated: no partial or zero-filled
// reads. `allocated(begin,end)` validates the span; `page(address)` returns the host bytes of
// the guest page holding `address`, at that address.
template<class Validator,class PageBytes>
bool read_window(const Window& w,uint64_t offset,uint8_t* out,size_t length,uint64_t null_guard,
                 Validator allocated,PageBytes page) {
    if(!length || offset>=w.size || length>w.size-offset) return false;
    const uint64_t address=uint64_t(w.base)+offset;
    if(!valid_ram_range(address,length,null_guard,allocated)) return false;
    size_t done=0;
    while(done<length) {
        const uint64_t a=address+done;
        const size_t chunk=std::min<uint64_t>(length-done,4096-(a%4096));
        const uint8_t* bytes=page(uint32_t(a));
        std::copy(bytes,bytes+chunk,out+done);
        done+=chunk;
    }
    return true;
}
}
