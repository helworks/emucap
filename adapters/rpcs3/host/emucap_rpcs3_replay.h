// Strict restart-journal wire codec. No emulator state capture or replay execution.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace emucap_rpcs3_replay {
struct Position {
    uint64_t tick=0, actor=0, sequence=0;
};
struct Event {
    uint64_t frame=0;
    uint8_t kind=0; // 0: producer held-button mask; 1: guest RAM write
    uint8_t region=0; // 0: vm; 1: main offset window. Held events use canonical 0.
    uint64_t address=0; // held mask for kind 0, region-relative byte address for kind 1
    std::vector<uint8_t> data;
    Position position{};
};
struct Snapshot {
    uint64_t frame=0;
    std::array<uint64_t,4> witness{}; // RAM, CPU, kernel, devices; all four are mandatory
    std::vector<Event> events;
    Position position{};
};
inline constexpr char kMagic[8]={'R','P','C','R','P','L','2','\0'};
inline constexpr uint64_t kHeldMask=0xffff; // 16 buttons in the RPC producer's button_names order
inline constexpr uint64_t kVmSize=1ULL<<32;
inline constexpr uint64_t kMainSize=0x10000000;
inline constexpr size_t kHeaderBytes=80, kEventBytes=50;

namespace detail {
inline bool fail(std::string& error,const char* message) { error=message; return false; }
inline void put(std::vector<uint8_t>& bytes,uint64_t value,unsigned width) {
    for(unsigned i=0;i<width;++i) bytes.push_back(uint8_t(value>>(8*i)));
}
inline bool get(const std::vector<uint8_t>& bytes,size_t& at,uint64_t& value,unsigned width) {
    if(at>bytes.size() || width>bytes.size()-at) return false;
    value=0;
    for(unsigned i=0;i<width;++i) value|=uint64_t(bytes[at++])<<(8*i);
    return true;
}
inline void put_position(std::vector<uint8_t>& bytes,const Position& position) {
    put(bytes,position.tick,8); put(bytes,position.actor,8); put(bytes,position.sequence,8);
}
inline bool get_position(const std::vector<uint8_t>& bytes,size_t& at,Position& position) {
    return get(bytes,at,position.tick,8) && get(bytes,at,position.actor,8) && get(bytes,at,position.sequence,8);
}
inline bool follows(const Position& before,const Position& after) {
    return after.tick>=before.tick && after.sequence>=before.sequence &&
        (after.tick!=before.tick || after.sequence!=before.sequence || after.actor==before.actor);
}
inline bool valid_event(const Event& event,std::string& error) {
    if(event.region>1) return fail(error,"unknown RPC replay region");
    if(event.kind==0) {
        if(event.region!=0 || !event.data.empty() || (event.address & ~kHeldMask))
            return fail(error,"invalid RPC held-button event");
    } else if(event.kind==1) {
        const uint64_t limit=event.region==0 ? kVmSize : kMainSize;
        // Subtraction after the address check prevents both 64-bit overflow and
        // a write crossing the selected logical region's exclusive upper bound.
        if(event.data.empty() || event.address>=limit || event.data.size()>limit-event.address)
            return fail(error,"invalid RPC RAM write range");
    } else return fail(error,"unknown RPC replay event kind");
    return true;
}
inline bool valid(const Snapshot& snapshot,std::string& error) {
    uint64_t previous=0;
    Position previous_position{};
    bool first=true;
    for(const auto& event:snapshot.events) {
        if(event.frame>snapshot.frame || event.frame<previous)
            return fail(error,"invalid RPC replay frame order");
        if(!valid_event(event,error)) return false;
        if(!follows(event.position,snapshot.position) || (!first && !follows(previous_position,event.position)))
            return fail(error,"invalid RPC replay instruction checkpoint order");
        previous=event.frame;
        previous_position=event.position;
        first=false;
    }
    return true;
}
} // namespace detail

// Checked encode and decode commit their output only on success. Diagnostics are
// replaced on failure and cleared on success. Same-frame events retain input order.
inline bool encode(const Snapshot& snapshot,std::vector<uint8_t>& out,std::string& error) {
    if(!detail::valid(snapshot,error)) return false;
    std::vector<uint8_t> bytes(kMagic,kMagic+sizeof kMagic);
    detail::put(bytes,snapshot.frame,8);
    detail::put_position(bytes,snapshot.position);
    for(auto value:snapshot.witness) detail::put(bytes,value,8);
    detail::put(bytes,snapshot.events.size(),8);
    for(const auto& event:snapshot.events) {
        detail::put(bytes,event.frame,8); detail::put_position(bytes,event.position);
        detail::put(bytes,event.kind,1);
        detail::put(bytes,event.region,1); detail::put(bytes,event.address,8);
        detail::put(bytes,event.data.size(),8);
        bytes.insert(bytes.end(),event.data.begin(),event.data.end());
    }
    out=std::move(bytes);
    error.clear();
    return true;
}
inline std::vector<uint8_t> encode(const Snapshot& snapshot) {
    std::vector<uint8_t> bytes;
    std::string error;
    if(!encode(snapshot,bytes,error)) throw std::invalid_argument(error);
    return bytes;
}
inline bool decode(const std::vector<uint8_t>& bytes,Snapshot& out,std::string& error) {
    if(bytes.size()<kHeaderBytes || std::memcmp(bytes.data(),kMagic,sizeof kMagic)!=0)
        return detail::fail(error,"not a complete RPCRPL2 instruction journal header");
    Snapshot candidate;
    size_t at=sizeof kMagic;
    uint64_t count=0;
    if(!detail::get(bytes,at,candidate.frame,8)) return detail::fail(error,"truncated RPC replay frame");
    if(!detail::get_position(bytes,at,candidate.position)) return detail::fail(error,"truncated RPC replay instruction checkpoint");
    for(auto& value:candidate.witness)
        if(!detail::get(bytes,at,value,8)) return detail::fail(error,"truncated RPC replay witnesses");
    if(!detail::get(bytes,at,count,8) || count>(bytes.size()-at)/kEventBytes)
        return detail::fail(error,"truncated RPC replay event count");
    candidate.events.reserve(static_cast<size_t>(count));
    uint64_t previous=0;
    for(uint64_t i=0;i<count;++i) {
        Event event;
        uint64_t kind=0,region=0,size=0;
        if(!detail::get(bytes,at,event.frame,8) || !detail::get_position(bytes,at,event.position) ||
           !detail::get(bytes,at,kind,1) ||
           !detail::get(bytes,at,region,1) || !detail::get(bytes,at,event.address,8) ||
           !detail::get(bytes,at,size,8) || size>bytes.size()-at)
            return detail::fail(error,"truncated RPC replay event bytes");
        if(event.frame>candidate.frame || event.frame<previous)
            return detail::fail(error,"invalid RPC replay frame order");
        event.kind=static_cast<uint8_t>(kind);
        event.region=static_cast<uint8_t>(region);
        event.data.assign(bytes.begin()+at,bytes.begin()+at+static_cast<size_t>(size));
        if(!detail::valid_event(event,error)) return false;
        at+=static_cast<size_t>(size);
        previous=event.frame;
        candidate.events.push_back(std::move(event));
    }
    if(at!=bytes.size()) return detail::fail(error,"trailing RPC replay journal bytes");
    if(!detail::valid(candidate,error)) return false;
    out=std::move(candidate);
    error.clear();
    return true;
}
} // namespace emucap_rpcs3_replay
