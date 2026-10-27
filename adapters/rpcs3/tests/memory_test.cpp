// Real protected guest mappings remain observable through the same RAM mirror.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_memory.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

int main() {
    using namespace emucap_rpcs3_memory;
    char path[]="/tmp/emucap-rpc-memory-XXXXXX";
    const int fd=mkstemp(path);
    assert(fd>=0 && unlink(path)==0 && ftruncate(fd,4*kPageBytes)==0);
    auto* guest=static_cast<uint8_t*>(mmap(nullptr,4*kPageBytes,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0));
    auto* mirror=static_cast<uint8_t*>(mmap(nullptr,4*kPageBytes,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0));
    assert(guest!=MAP_FAILED && mirror!=MAP_FAILED);
    for(size_t i=0;i<4*kPageBytes;++i) guest[i]=uint8_t((i*17)%251);
    assert(mprotect(guest,2*kPageBytes,PROT_NONE)==0);
    assert(mprotect(guest+2*kPageBytes,kPageBytes,PROT_READ)==0);
    std::array<uint8_t,4> page_flags{{0,0x80,0x81,0x83}};
    std::vector<uint64_t> seen;
    std::vector<uint8_t> seen_flags;
    unsigned reads=0;
    auto flags=[&](uint64_t address) {
        const auto value=page_flags.at(address/kPageBytes);
        return std::make_pair(bool(value&0x80),value);
    };
    auto reader=[&](uint64_t address,uint8_t* out,size_t size) {
        assert(address>=kPageBytes && size==kPageBytes);
        ++reads;
        std::memcpy(out,mirror+address,size);
        return true;
    };
    auto observer=[&](uint64_t address,uint8_t raw_flags,const uint8_t* bytes,size_t size) {
        assert(size==kPageBytes && std::equal(bytes,bytes+size,mirror+address));
        seen.push_back(address); seen_flags.push_back(raw_flags);
        return true;
    };
    std::string error="stale";
    assert(scan_allocated_ram(4,flags,reader,observer,error));
    assert(error.empty() && reads==3);
    assert((seen==std::vector<uint64_t>{kPageBytes,2*kPageBytes,3*kPageBytes}));
    assert((seen_flags==std::vector<uint8_t>{0x80,0x81,0x83}));
    // Writable mirror and protected guest view alias the real bytes, not a copy.
    mirror[2*kPageBytes+7]^=0xff;
    assert(guest[2*kPageBytes+7]==mirror[2*kPageBytes+7]);
    seen.clear(); seen_flags.clear();
    page_flags[2]=0x85;
    assert(scan_allocated_ram(4,flags,reader,observer,error));
    assert(seen_flags[1]==0x85);
    seen.clear();
    auto failed_read=[](uint64_t,uint8_t*,size_t) { return false; };
    assert(!scan_allocated_ram(4,flags,failed_read,observer,error));
    assert(!error.empty() && seen.empty());
    auto reject=[](uint64_t,uint8_t,const uint8_t*,size_t) { return false; };
    assert(!scan_allocated_ram(4,flags,reader,reject,error) && !error.empty());
    auto unmapped=[](uint64_t) { return std::make_pair(false,uint8_t(0)); };
    assert(scan_allocated_ram(4,unmapped,failed_read,reject,error) && error.empty());
    assert(!scan_allocated_ram(kGuestPages+1,unmapped,reader,observer,error));
    assert(!error.empty());
    assert(munmap(guest,4*kPageBytes)==0 && munmap(mirror,4*kPageBytes)==0);
    assert(close(fd)==0);
}
