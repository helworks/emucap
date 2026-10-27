// Checkpoint replay orchestration. Native execution, quiescence and restart stay with the bridge.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_replay.h"
#include <optional>

namespace emucap_rpcs3_replay {
// Absence means capture is incomplete, not an empty domain or a digest of zero.
struct ObservedWitness {
    std::array<std::optional<uint64_t>,4> domains{};
    bool complete(std::array<uint64_t,4>& out,std::string& error) const {
        static const char* names[]={"RAM","CPU","kernel","devices"};
        for(size_t i=0;i<domains.size();++i) {
            if(!domains[i]) { error=std::string("RPC replay witness unavailable: ")+names[i]; return false; }
        }
        for(size_t i=0;i<domains.size();++i) out[i]=*domains[i];
        error.clear(); return true;
    }
};
class ReplaySession {
public:
    enum class Checkpoint { inactive, pending, restored, failed };
    bool replaying() const { return phase_!=Phase::live; }
    const std::vector<Event>& events() const { return snapshot_.events; }
    uint64_t held_mask() const {
        uint64_t mask=0;
        for(const auto& event:snapshot_.events) if(event.kind==0) mask=event.address;
        return mask;
    }
    bool record(Event event,std::string& error) {
        if(replaying()) { error="cannot append live RPC events during replay"; return false; }
        if(!detail::valid_event(event,error)) return false;
        if(event.frame<snapshot_.frame || !detail::follows(snapshot_.position,event.position)) {
            error="live RPC event predates its restored boundary"; return false;
        }
        if(!snapshot_.events.empty()) {
            const auto& previous=snapshot_.events.back();
            if(event.frame<previous.frame || !detail::follows(previous.position,event.position)) {
                error="live RPC event moved behind its recorded checkpoint"; return false;
            }
        }
        snapshot_.events.push_back(std::move(event)); error.clear(); return true;
    }
    bool save(uint64_t frame,Position position,const ObservedWitness& observed,
              std::vector<uint8_t>& bytes,std::string& error) const {
        if(replaying()) { error="cannot save an incomplete RPC replay"; return false; }
        Snapshot candidate=snapshot_;
        candidate.frame=frame; candidate.position=position;
        if(!observed.complete(candidate.witness,error)) return false;
        return encode(candidate,bytes,error);
    }
    // Validate first; a malformed handoff never replaces the existing journal/session.
    bool begin(const std::vector<uint8_t>& bytes,uint64_t outer_frame,std::string& error) {
        Snapshot candidate;
        if(!decode(bytes,candidate,error)) return false;
        if(candidate.frame!=outer_frame) { error="RPC replay handoff frame mismatch"; return false; }
        snapshot_=std::move(candidate); next_=0; phase_=Phase::loading; failure_.clear();
        error.clear(); return true;
    }
    // Call at acknowledged logical checkpoints, before the next guest mutation.
    // apply(event,error) must perform the original external operation without recording it.
    // capture(observed,error) must observe all four domains without advancing execution.
    // The bridge keeps the guest stopped and publishes handoff success ONLY on restored.
    template<class Apply,class Capture>
    Checkpoint checkpoint(uint64_t frame,Position position,Apply apply,Capture capture,std::string& error) {
        if(phase_==Phase::failed) { error=failure_; return Checkpoint::failed; }
        if(phase_==Phase::live) { error.clear(); return Checkpoint::inactive; }
        while(next_<snapshot_.events.size()) {
            const auto& event=snapshot_.events[next_];
            const auto match=compare(frame,position,event.frame,event.position);
            if(match==Match::before) { error.clear(); return Checkpoint::pending; }
            if(match==Match::missed) return fail("RPC replay missed a recorded instruction checkpoint",error);
            if(!apply(event,error)) return fail(error.empty() ? "RPC replay event failed" : error,error);
            ++next_;
        }
        const auto match=compare(frame,position,snapshot_.frame,snapshot_.position);
        if(match==Match::before) { error.clear(); return Checkpoint::pending; }
        if(match==Match::missed) return fail("RPC replay missed its snapshot checkpoint",error);
        ObservedWitness observed;
        if(!capture(observed,error)) return fail(error.empty() ? "RPC replay capture failed" : error,error);
        std::array<uint64_t,4> actual{};
        if(!observed.complete(actual,error)) return fail(error,error);
        if(actual!=snapshot_.witness) return fail("RPC replay four-domain witness mismatch",error);
        phase_=Phase::live;
        error.clear(); return Checkpoint::restored;
    }
private:
    enum class Phase { live, loading, failed };
    enum class Match { before, equal, missed };
    static Match compare(uint64_t frame,Position position,uint64_t target_frame,Position target) {
        if(frame>target_frame || position.tick>target.tick || position.sequence>target.sequence) return Match::missed;
        if(frame==target_frame && position.tick==target.tick && position.sequence==target.sequence)
            return position.actor==target.actor ? Match::equal : Match::missed;
        return Match::before;
    }
    Checkpoint fail(std::string message,std::string& error) {
        failure_=std::move(message); error=failure_; phase_=Phase::failed; return Checkpoint::failed;
    }
    Snapshot snapshot_{};
    size_t next_=0;
    Phase phase_=Phase::live;
    std::string failure_;
};
} // namespace emucap_rpcs3_replay
