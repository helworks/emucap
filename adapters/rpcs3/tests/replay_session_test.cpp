// Same-frame replay events, complete domain checks and failure-before-publication.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_replay_session.h"
#include <cassert>
using namespace emucap_rpcs3_replay;
using Result=ReplaySession::Checkpoint;
int main() {
    Snapshot snapshot{0,{{11,22,33,44}},
        {{0,0,0,3,{},Position{10,1,10}},
         {0,1,0,0x10000,{17},Position{20,2,20}},
         {0,1,0,0x10000,{29},Position{20,2,20}}},Position{30,1,30}};
    const auto bytes=encode(snapshot);
    ObservedWitness complete{{11,22,33,44}};
    std::string error;
    ReplaySession session;
    assert(session.begin(bytes,0,error));
    unsigned applied=0,captured=0;
    std::vector<uint64_t> values;
    auto apply=[&](const Event& event,std::string&) {
        ++applied; values.push_back(event.kind==0 ? event.address : event.data.at(0)); return true;
    };
    auto capture=[&](ObservedWitness& out,std::string&) { ++captured; out=complete; return true; };
    assert(session.checkpoint(0,{9,1,9},apply,capture,error)==Result::pending && applied==0);
    assert(session.checkpoint(0,{10,1,10},apply,capture,error)==Result::pending && applied==1);
    assert(session.checkpoint(0,{19,2,19},apply,capture,error)==Result::pending && applied==1);
    assert(session.checkpoint(0,{20,2,20},apply,capture,error)==Result::pending && applied==3);
    assert(session.checkpoint(0,{20,2,20},apply,capture,error)==Result::pending && applied==3);
    assert((values==std::vector<uint64_t>{3,17,29}) && captured==0);
    assert(session.checkpoint(0,{30,1,30},apply,capture,error)==Result::restored);
    assert(captured==1 && !session.replaying() && session.held_mask()==3);
    assert(!session.record({0,0,0,0,{},Position{29,1,29}},error) && session.held_mask()==3);
    assert(session.checkpoint(0,{30,1,30},apply,capture,error)==Result::inactive && captured==1);
    assert(session.record({0,0,0,0,{},Position{31,1,31}},error));
    std::vector<uint8_t> saved;
    assert(session.save(0,{31,1,31},complete,saved,error));
    Snapshot continued;
    assert(decode(saved,continued,error) && continued.events.size()==4 && session.held_mask()==0);
    // A valid zero digest is distinct from an absent domain.
    ObservedWitness partial{{11,22,33,std::nullopt}};
    std::vector<uint8_t> untouched{8,9};
    assert(!session.save(0,{31,1,31},partial,untouched,error));
    assert((untouched==std::vector<uint8_t>{8,9}) && error.find("devices")!=std::string::npos);
    partial.domains[3]=0;
    assert(session.save(0,{31,1,31},partial,saved,error));
    for(int failure=0;failure<7;++failure) {
        ReplaySession replay;
        assert(replay.begin(bytes,0,error));
        auto reject_apply=[&](const Event&,std::string& reason) { reason="write denied"; return failure!=3; };
        auto observed=[&](ObservedWitness& out,std::string& reason) {
            out=complete;
            if(failure==4) out.domains[3]=45;
            if(failure==5) out.domains[3].reset();
            if(failure==6) { reason="unacknowledged device"; return false; }
            return true;
        };
        Result result;
        if(failure==0) result=replay.checkpoint(0,{11,1,11},reject_apply,observed,error);
        else if(failure==1) result=replay.checkpoint(0,{10,2,10},reject_apply,observed,error);
        else if(failure==2) result=replay.checkpoint(1,{10,1,10},reject_apply,observed,error);
        else {
            result=replay.checkpoint(0,{10,1,10},reject_apply,observed,error);
            if(result!=Result::failed) result=replay.checkpoint(0,{20,2,20},reject_apply,observed,error);
            if(result!=Result::failed) result=replay.checkpoint(0,{30,1,30},reject_apply,observed,error);
        }
        assert(result==Result::failed && !error.empty() && replay.replaying());
        unsigned callbacks=0;
        auto no_apply=[&](const Event&,std::string&) { ++callbacks; return true; };
        assert(replay.checkpoint(0,{30,1,30},no_apply,capture,error)==Result::failed && callbacks==0);
    }
    // Each domain independently gates save and restore. A failed target must
    // remain stopped even if the next capture would provide corrected data.
    const char* domain_names[]={"RAM","CPU","kernel","devices"};
    for(size_t domain=0;domain<complete.domains.size();++domain) {
        const Position target{30,1,30};
        Snapshot boundary{0,{{11,22,33,44}},{},target};
        auto missing=complete;
        missing.domains[domain].reset();
        ReplaySession live;
        std::vector<uint8_t> sentinel{8,9};
        assert(!live.save(0,target,missing,sentinel,error));
        assert((sentinel==std::vector<uint8_t>{8,9}));
        assert(error==std::string("RPC replay witness unavailable: ")+domain_names[domain]);
        for(bool absent:{false,true}) for(bool pending_write:{false,true}) {
            auto restore_boundary=boundary;
            if(pending_write)
                restore_boundary.events.push_back({0,1,0,0x10000,{17},target});
            ReplaySession rejected;
            assert(rejected.begin(encode(restore_boundary),0,error));
            unsigned writes=0,reads=0;
            unsigned guest_byte=0;
            auto apply_write=[&](const Event& event,std::string&) {
                assert(event.kind==1&&event.address==0x10000&&event.data==std::vector<uint8_t>{17});
                ++writes;guest_byte+=event.data[0];return true;
            };
            auto wrong_domain=[&](ObservedWitness& out,std::string&) {
                ++reads;out=complete;
                if(absent)out.domains[domain].reset();
                else out.domains[domain]=*complete.domains[domain]+1;
                return true;
            };
            assert(rejected.checkpoint(0,target,apply_write,wrong_domain,error)==Result::failed);
            assert(rejected.replaying()&&writes==unsigned(pending_write)&&reads==1);
            assert(guest_byte==(pending_write?17u:0u));
            const auto failure_reason=error;
            assert(failure_reason==(absent ? std::string("RPC replay witness unavailable: ")+domain_names[domain]
                                          : "RPC replay four-domain witness mismatch"));
            auto corrected=[&](ObservedWitness& out,std::string&) {++reads;out=complete;return true;};
            assert(rejected.checkpoint(0,target,apply_write,corrected,error)==Result::failed);
            assert(error==failure_reason&&writes==unsigned(pending_write)&&reads==1);
            assert(guest_byte==(pending_write?17u:0u));
            assert(!rejected.record({0,0,0,0,{},target},error));
            assert(!rejected.save(0,target,complete,sentinel,error));
            assert((sentinel==std::vector<uint8_t>{8,9}));
        }
        auto zero=complete;zero.domains[domain]=0;
        std::vector<uint8_t> zero_bytes;
        assert(live.save(0,target,zero,zero_bytes,error));
        Snapshot decoded_zero;
        assert(decode(zero_bytes,decoded_zero,error)&&decoded_zero.witness[domain]==0);
        ReplaySession restored_zero;
        assert(restored_zero.begin(zero_bytes,0,error));
        auto unexpected_apply=[](const Event&,std::string&) {assert(false);return false;};
        auto capture_zero=[&](ObservedWitness& out,std::string&) {out=zero;return true;};
        assert(restored_zero.checkpoint(0,target,unexpected_apply,capture_zero,error)==Result::restored);
        assert(!restored_zero.replaying());
    }
    ReplaySession atomic;
    assert(atomic.record({0,0,0,7,{},Position{}},error));
    auto broken=bytes; broken.pop_back();
    assert(!atomic.begin(broken,0,error) && !atomic.replaying() && atomic.held_mask()==7);
    assert(!atomic.begin(bytes,1,error) && !atomic.replaying() && atomic.held_mask()==7);
    assert(!atomic.record({0,0,0,1,{},Position{0,2,0}},error) && atomic.held_mask()==7);
}
