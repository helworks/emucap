// Strict RPC restart-journal contract, independent wire oracle and atomic failure checks.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_replay.h"
#include <cstdio>
#include <limits>

using namespace emucap_rpcs3_replay;
static unsigned checks=0, failures=0;
static void check(bool ok,const char* why) {
    ++checks;
    if(!ok) { ++failures; std::fprintf(stderr,"FAIL: %s\n",why); }
}
static bool same(const Snapshot& a,const Snapshot& b) {
    auto position=[](const Position& x,const Position& y) { return x.tick==y.tick && x.actor==y.actor && x.sequence==y.sequence; };
    if(a.frame!=b.frame || !position(a.position,b.position) || a.witness!=b.witness || a.events.size()!=b.events.size()) return false;
    for(size_t i=0;i<a.events.size();++i) {
        const auto &x=a.events[i],&y=b.events[i];
        if(x.frame!=y.frame || !position(x.position,y.position) || x.kind!=y.kind || x.region!=y.region || x.address!=y.address || x.data!=y.data) return false;
    }
    return true;
}
static void put(std::vector<uint8_t>& bytes,uint64_t value,unsigned width) {
    for(unsigned i=0;i<width;++i) bytes.push_back(uint8_t(value>>(8*i)));
}
static void overwrite(std::vector<uint8_t>& bytes,size_t at,uint64_t value,unsigned width) {
    for(unsigned i=0;i<width;++i) bytes[at+i]=uint8_t(value>>(8*i));
}
// Deliberately independent of codec helpers; also permits malformed semantic cases.
static std::vector<uint8_t> raw(const Snapshot& s) {
    std::vector<uint8_t> bytes{'R','P','C','R','P','L','2',0};
    put(bytes,s.frame,8);
    put(bytes,s.position.tick,8); put(bytes,s.position.actor,8); put(bytes,s.position.sequence,8);
    for(auto value:s.witness) put(bytes,value,8);
    put(bytes,s.events.size(),8);
    for(const auto& e:s.events) {
        put(bytes,e.frame,8);
        put(bytes,e.position.tick,8); put(bytes,e.position.actor,8); put(bytes,e.position.sequence,8);
        put(bytes,e.kind,1); put(bytes,e.region,1);
        put(bytes,e.address,8); put(bytes,e.data.size(),8);
        bytes.insert(bytes.end(),e.data.begin(),e.data.end());
    }
    return bytes;
}
static Snapshot sentinel() { return {777,{{11,22,33,44}},{{700,0,0,3,{}}}}; }
static void rejects(const std::vector<uint8_t>& bytes,const char* why) {
    Snapshot out=sentinel(); const Snapshot before=out; std::string error="stale";
    const bool accepted=decode(bytes,out,error);
    check(!accepted,why);
    check(same(out,before),"failed decode must preserve frame, all witnesses and journal");
    check(!error.empty() && error!="stale","failed decode supplies its diagnostic");
}
static void roundtrip(const Snapshot& s,const char* why) {
    std::vector<uint8_t> bytes{9,8,7}; std::string error="stale";
    check(encode(s,bytes,error),why);
    check(error.empty(),"successful encode clears stale diagnostics");
    check(bytes==raw(s),"wire format matches independent little-endian oracle");
    check(encode(s)==bytes,"convenience encode matches checked overload");
    Snapshot restored=sentinel(); error="stale";
    check(decode(bytes,restored,error),"round trip decodes");
    check(error.empty() && same(restored,s),"all four witnesses and ordered events round trip exactly");
}

int main() {
    Snapshot base{9,{{0x0123456789abcdefULL,0xfedcba9876543210ULL,0,UINT64_MAX}},
        {{0,0,0,3,{}},{2,1,0,0x80000000,{1,2,3}},
         {2,1,1,0x100,{4,5,6,7}},{9,0,0,0,{}}}};
    roundtrip(base,"mixed VM/main writes and button events encode");
    roundtrip(Snapshot{},"empty frame-zero snapshot is valid");
    auto bytes=encode(base);
    check(bytes.size()==287,"instruction checkpoints are mandatory in the wire format");
    for(size_t i=0;i<8;++i) {
        auto bad=bytes; bad[i]^=1; rejects(bad,"all magic bytes, including terminal NUL, are checked");
    }
    for(size_t n=0;n<bytes.size();++n)
        rejects(std::vector<uint8_t>(bytes.begin(),bytes.begin()+n),"every truncated prefix is rejected");
    auto bad=bytes; bad.push_back(0); rejects(bad,"trailing bytes are rejected");
    bad=bytes; overwrite(bad,72,UINT64_MAX,8); rejects(bad,"unbounded event count is rejected before allocation");
    bad=bytes; bad[6]='1'; rejects(bad,"frame-only journals cannot supply instruction checkpoints");

    auto s=base; s.events[1].frame=10; rejects(raw(s),"events after snapshot are rejected");
    s=base; s.events[1].frame=4; rejects(raw(s),"retroactive frame order is rejected");
    roundtrip({UINT64_MAX,base.witness,{{UINT64_MAX,0,0,0xffff,{}}}},"full frame/mask width is preserved");
    roundtrip({0,base.witness,{{0,1,0,0x10000,{1}},{0,1,0,0x10000,{2}}}},"same-frame conflicting writes keep append order");

    for(uint8_t kind:{uint8_t(2),uint8_t(255)}) {
        s=base; s.events[0].kind=kind; rejects(raw(s),"unknown event kind is rejected");
    }
    for(uint8_t region:{uint8_t(2),uint8_t(255)}) {
        s=base; s.events[1].region=region; rejects(raw(s),"unknown RAM region is rejected");
        s=base; s.events[0].region=region; rejects(raw(s),"unknown held-event region is rejected");
    }
    s=base; s.events[0].region=1; rejects(raw(s),"held mask uses canonical region zero");
    s=base; s.events[0].address=0x10000; rejects(raw(s),"unsupported mask bit 16 is rejected");
    s=base; s.events[0].address=1ULL<<63; rejects(raw(s),"high held-mask bits cannot truncate away");
    s=base; s.events[0].data={1}; rejects(raw(s),"held mask cannot carry write bytes");
    s=base; s.events[1].data.clear(); rejects(raw(s),"RAM writes must be nonempty");
    s=base; s.events[1].address=UINT64_MAX; rejects(raw(s),"64-bit address overflow is rejected");
    s=base; s.events[1].address=0x100000000ULL; rejects(raw(s),"VM address outside 32-bit domain is rejected");
    s=base; s.events[1].address=0xffffffffULL; rejects(raw(s),"VM write crossing exclusive limit is rejected");
    s=base; s.events[2].address=0x10000000; rejects(raw(s),"main offset outside 256MiB window is rejected");
    s=base; s.events[2].address=0x0fffffff; rejects(raw(s),"main write crossing exclusive limit is rejected");
    roundtrip({0,base.witness,{{0,1,0,0xffffffffULL,{1}},{0,1,1,0x0fffffff,{2}}}},"last byte of each logical region is valid");
    roundtrip({0,base.witness,{{0,1,0,0,{1}},{0,1,1,0,{2}}}},"mapping availability is deferred to the backend");

    s={0,base.witness,{{0,1,0,0x10000,{1}}}};
    bad=raw(s); overwrite(bad,122,UINT64_MAX,8); rejects(bad,"hostile 64-bit data length cannot overflow parsing");
    bad=raw(s); overwrite(bad,122,2,8); rejects(bad,"declared write bytes must be present");
    std::vector<uint8_t> output{7,8,9}; const auto before=output; std::string error;
    s.events[0].region=255;
    check(!encode(s,output,error) && output==before && !error.empty(),"checked encode rejects invalid event without changing output");
    bool threw=false;
    try { (void)encode(s); } catch(const std::invalid_argument&) { threw=true; }
    check(threw,"convenience encode refuses invalid snapshots");
    s=base;
    s.position={100,4,200};
    s.events[0].position={0,1,1}; s.events[1].position={20,2,30};
    s.events[2].position={20,2,30}; s.events[3].position=s.position;
    roundtrip(s,"instruction position distinguishes events in the same video frame");
    auto checkpoint=s;
    checkpoint.events[1].position.tick=101; rejects(raw(checkpoint),"event tick after snapshot is rejected");
    checkpoint=s;
    checkpoint.events[1].position.sequence=201; rejects(raw(checkpoint),"event sequence after snapshot is rejected");
    checkpoint=s;
    checkpoint.events[2].position.tick=19; rejects(raw(checkpoint),"retroactive instruction tick is rejected");
    checkpoint=s;
    checkpoint.events[2].position.sequence=29; rejects(raw(checkpoint),"retroactive logical sequence is rejected");
    checkpoint=s;
    checkpoint.events[2].position.actor=3; rejects(raw(checkpoint),"actor cannot change within an identical checkpoint");
    checkpoint=s;
    checkpoint.events[3].position.actor=3; rejects(raw(checkpoint),"snapshot actor must match its last identical checkpoint");
    checkpoint={}; checkpoint.position={UINT64_MAX,UINT64_MAX,UINT64_MAX};
    checkpoint.events={{0,0,0,0,{},checkpoint.position}};
    roundtrip(checkpoint,"all instruction checkpoint words retain their full width");
    std::printf("rpcs3 replay codec: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
