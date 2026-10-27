// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
namespace emucap_vita {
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
}
