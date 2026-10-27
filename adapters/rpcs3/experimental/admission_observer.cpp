// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "admission_observer.h"
#include "emucap_rpcs3.h"
#include "emucap_rpcs3_fxo_admission.h"
#include "Emu/IdManager.h"
#include <limits>
namespace emucap_rpcs3::admission_observer {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
struct Retained {
  const Guard& guard;
  bool actual() const {
    return guard.generation&&guard.coordinator&&
      emucap_rpcs3_pause_coordinator()==guard.coordinator&&
      guard.coordinator->is_quiescent(guard.generation);
  }
  bool checkpoint(std::string& error) const {
    if(!guard.all_writers_excluded||!guard.idm_lifetimes||!guard.fxo_lifetimes||
       !guard.fxo_created_entries||!guard.verify_retained||!actual())
      return fail(error,"FXO admission requires actual quiescence and retained IDM/FXO/nonempty created-entry lifetimes");
    const bool retained=guard.verify_retained(guard.generation,error);
    // A verifier returning true may itself revoke or replace the coordinator.
    if(!actual())return fail(error,"FXO admission actual coordinator/generation revoked inside lease verifier");
    if(!retained){if(error.empty())error="FXO admission retained lifetime verification failed";return false;}
    return true;
  }
};
}
bool capture(const Guard& requested,std::span<const Proof> captured,Result& output,std::string& error) {
  auto reject=[&](std::string why){
    output={};output.failure=why.empty()?"FXO admission observation failed":std::move(why);
    error=output.failure;return false;
  };
#if defined(__cpp_exceptions)
  try {
#endif
    // Copy before clearing: callers may reuse the previous proof vector as input.
    Result result;result.proofs.assign(captured.begin(),captured.end());
    output={};error.clear();
    const Guard guard=requested; // Callback edits to the caller's Guard cannot retarget this capture.
    const Retained held{guard};
    if(!held.checkpoint(error))return reject(error);
    if(!g_fxo->is_init())return reject("FXO admission requires initialized native inventory");
    const auto& providers=guard.diagnostic_providers;
    if(!providers[0]||!providers[1]||providers[0]==providers[1])
      return reject("FXO admission requires two distinct exact native diagnostic providers");
    std::vector<diagnostic_identity::Binding> bindings;
    for(const auto provider:providers){
      if(!held.checkpoint(error))return reject(error);
      const auto pair=provider();
      if(!held.actual())return reject("FXO admission actual coordinator/generation revoked inside diagnostic provider");
      if(!held.checkpoint(error))return reject(error);
      bindings.insert(bindings.end(),pair.begin(),pair.end());
    }
    // Validate BOTH exact normal/dynamic descriptor pairs, even if absent.
    if(!diagnostic_identity::identify_entries({},bindings,result.diagnostics,error))return reject(error);
    std::vector<diagnostic_identity::Entry> diagnostic_entries;
    // Iterator walks only m_info/m_order CREATED entries, never static typelist.
    // The caller-retained nonempty lifecycle witness is required before begin().
    for(const auto& entry:*g_fxo){
      if(result.raw_count==std::numeric_limits<uint64_t>::max())
        return reject("FXO native inventory cardinality overflow");
      ++result.raw_count;
      if(!entry.second||entry.first.name.empty()||!entry.first.destroy)
        return reject("FXO native created entry has invalid descriptor/object metadata");
      const std::string name(entry.first.name);
      if(name=="logged_t"){
        diagnostic_entries.push_back({entry.first.name,&entry.first,entry.first.destroy,entry.second});
        std::vector<diagnostic_identity::Receipt> recognized;
        if(!diagnostic_identity::identify_entries(std::span(&diagnostic_entries.back(),1),bindings,recognized,error))
          return reject(error);
        size_t matches=0;
        for(const auto& receipt:recognized)if(receipt.present){
          result.canonical_families.push_back(receipt.family);++matches;
        }
        if(matches!=1)return reject("raw diagnostic FXO has no unique exact native identity");
      }else result.canonical_families.push_back(name);
    }
    if(!result.raw_count||result.raw_count!=result.canonical_families.size())
      return reject("FXO canonicalization changed complete created inventory cardinality");
    // Aggregate identification also rejects duplicate initialized families.
    if(!diagnostic_identity::identify_entries(diagnostic_entries,bindings,result.diagnostics,error))return reject(error);
    for(const auto& receipt:result.diagnostics)if(receipt.present)
      result.proofs.push_back({receipt.family,guard.generation,3,true}); // Presence/size/alignment ONLY.
    std::vector<std::string_view> census;
    for(const auto& family:result.canonical_families)census.push_back(family);
    std::vector<fxo_admission::Receipt> proofs;
    for(const auto& proof:result.proofs)proofs.push_back({proof.family,proof.generation,proof.words,proof.complete});
    result.admitted=fxo_admission::admit(fxo_admission::pin,census,proofs,guard.generation,result.failure);
    // FINAL callback is bracketed too; revoked outputs must never be published.
    if(!held.checkpoint(error))return reject(error);
    output=std::move(result);
    if(!output.admitted){error=output.failure;return false;}
    error.clear();return true;
#if defined(__cpp_exceptions)
  }catch(...){return reject("FXO admission callback or observation threw; no result published");}
#endif
}
}
