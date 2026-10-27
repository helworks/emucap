// Vita3K experimental replay payload; validates the actual replay witness before load succeeds.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
namespace emucap_vita_replay {
struct Event {
    uint64_t frame=0;
    uint8_t kind=0; // 0 held SceCtrl bits; 1 allocated guest RAM write
    uint32_t address=0;
    std::vector<uint8_t> data;
};
inline void put(std::vector<uint8_t>& out,uint64_t n,unsigned bytes) {
    for(unsigned i=0;i<bytes;++i) out.push_back(n>>(8*i));
}
inline bool get(const std::vector<uint8_t>& in,size_t& at,uint64_t& n,unsigned bytes) {
    if(at>in.size() || bytes>in.size()-at) return false;
    n=0; for(unsigned i=0;i<bytes;++i) n|=uint64_t(in[at++])<<(8*i);
    return true;
}
inline std::vector<uint8_t> encode(uint64_t frame,uint64_t witness,const std::vector<Event>& log) {
    const char magic[]="VITARPL1";
    std::vector<uint8_t> out(magic,magic+8);
    put(out,frame,8); put(out,witness,8); put(out,log.size(),8);
    for(auto &e:log) {
        put(out,e.frame,8); put(out,e.kind,1); put(out,e.address,4); put(out,e.data.size(),4);
        out.insert(out.end(),e.data.begin(),e.data.end());
    }
    return out;
}
inline bool decode(const std::vector<uint8_t>& in,uint64_t& frame,uint64_t& witness,
                   std::vector<Event>& log,std::string& error) {
    auto fail=[&](const char* why) {error=why; return false;};
    if(in.size()<32 || std::memcmp(in.data(),"VITARPL1",8)) return fail("not a Vita3K replay payload");
    size_t at=8; uint64_t count=0;
    if(!get(in,at,frame,8)||!get(in,at,witness,8)||!get(in,at,count,8)||count>(in.size()-at)/17)
        return fail("truncated Vita3K replay header/log");
    std::vector<Event> result;
    for(uint64_t i=0;i<count;++i) {
        Event e; uint64_t kind=0,address=0,size=0;
        if(!get(in,at,e.frame,8)||!get(in,at,kind,1)||!get(in,at,address,4)||!get(in,at,size,4)||size>in.size()-at)
            return fail("truncated Vita3K replay event");
        if(e.frame>frame || (!result.empty() && e.frame<result.back().frame)) return fail("invalid replay frame order");
        if(kind==0) {
            if(size || (address & ~0xFCF9ULL)) return fail("invalid Vita buttons");
        } else if(kind==1) {
            if(!size || size>(1ULL<<32)-address) return fail("invalid Vita RAM write");
        } else return fail("unknown Vita replay event");
        e.kind=kind; e.address=address;
        e.data.assign(in.begin()+at,in.begin()+at+size); at+=size;
        result.push_back(std::move(e));
    }
    if(at!=in.size()) return fail("trailing Vita replay bytes");
    log=std::move(result); return true;
}
} // namespace emucap_vita_replay
