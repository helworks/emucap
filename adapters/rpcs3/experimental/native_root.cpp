// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_root.h"
#include "native_observe.h"
#include "admission_observer.h"
#include "emucap_rpcs3_fxo_admission.h"
#include "emucap_rpcs3_observation_guard.h"
#include "emucap_producer.h"
#include "Emu/RSX/RSXThread.h"
#include <algorithm>
#include <map>
#include <filesystem>

namespace emucap_rpcs3::native_root {
bool capture(uint64_t generation,const std::function<bool()>& frozen,
             const observe::Partial& captured,Status& output,std::string& error) {
  output={};
  if(!generation||!captured.capture_complete||!captured.capture_serial||
     captured.capture_generation!=generation) {
    error="Native Root capture provenance is incomplete or belongs to another generation";
    return false;
  }
  observation_guard::Guard<&::rsx::get_current_renderer> guard(generation,frozen);
  if(!guard.check(error))return false;
  Status result;result.generation=captured.capture_generation;
  result.capture_serial=captured.capture_serial;result.attempted=true;
  std::vector<admission_observer::Proof> proofs;
  std::map<std::string,uint64_t> typed;
  auto measured=[&](const auto& statuses) {
    for(const auto& status:statuses) {
      // These are successful individual typed helper calls performed by the
      // current inventory capture, never a reconstructed aggregate hash/count.
      if(status.status!="captured"||!status.words)continue;
      if(!typed.emplace(status.family,status.words).second)return false;
      proofs.push_back({status.family,captured.capture_generation,status.words,true});
    }
    return true;
  };
  if(!measured(captured.own_fields_status)||!measured(captured.service_status)) {
    error="duplicate actual typed Root capture receipt";return false;
  }
  result.typed_count=proofs.size();
  result.raw_count=captured.fxo_types.size();
  for(const auto& name:captured.fxo_types) {
    const auto rule=fxo_admission::classify(name);
    Family row;row.name=name;row.generation=captured.capture_generation;
    const auto found=typed.find(name);
    if(found!=typed.end()){row.typed_capture=true;row.words=found->second;}
    switch(rule.kind) {
    case fxo_admission::Kind::projected:
      row.category="projected";
      if(!row.typed_capture)row.reason="eligible family lacks a wired individual typed capture receipt";
      break;
    case fxo_admission::Kind::host_diagnostic:row.category="host_diagnostic";break;
    case fxo_admission::Kind::typed_diagnostic:
      row.category="typed_diagnostic";row.reason="exact native descriptor receipt not wired";break;
    case fxo_admission::Kind::guest_state:
      row.category="guest_state";row.reason="guest state lacks reviewed complete projection";break;
    case fxo_admission::Kind::unreviewed:
      row.category="unreviewed";row.reason="initialized family remains unreviewed";break;
    default:
      row.category="unknown";
      row.reason=name=="logged_t"?"raw diagnostic identity must be recognized by exact descriptor":"outside reviewed Native census";
    }
    result.families.push_back(std::move(row));
  }
  result.missing_contracts={
    "global Native Root writer exclusion is not established by CPU/HLE/RSX pause",
    "retained FXO lifecycle/nonempty-created-entry lease is not installed",
    "strict admission diagnostic descriptor providers are not wired",
    "kernel and device witnesses remain incomplete; partial digests cannot substitute"
  };
  // Actual coordinator/generation are supplied, but no invented lease bits.
  // In particular the family-specific observer holds do not close Native pad,
  // USB, Vulkan auxiliary producers, or global FXO lifecycle writers.
  admission_observer::Guard requested;
  requested.coordinator=emucap_rpcs3_pause_coordinator();
  requested.generation=generation;
  requested.verify_retained=[](uint64_t,std::string& why) {
    why="Native Root global writer/FXO lifetime contract remains unknown";return false;
  };
  admission_observer::Result strict;
  std::string admission_error;
  result.admitted=admission_observer::capture(requested,proofs,strict,admission_error);
  result.admission_error=std::move(admission_error);
  if(result.admitted) {
    error="Native Root unexpectedly admitted without its global contracts";return false;
  }
  if(!guard.check(error))return false;
  output=std::move(result);error.clear();return true;
}
bool write_trace(const Status& status,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error) {
  using emucap_producer::Json;
  Json root=Json::object();root.set("schema",Json(1));
  root.set("generation",Json(static_cast<unsigned long long>(status.generation)));
  root.set("capture_serial",Json(static_cast<unsigned long long>(status.capture_serial)));
  root.set("provenance_is_metadata_only",Json(true));
  root.set("tick",Json(static_cast<unsigned long long>(tick)));
  root.set("actor",Json(static_cast<unsigned long long>(actor)));
  root.set("sequence",Json(static_cast<unsigned long long>(sequence)));
  root.set("attempted",Json(status.attempted));root.set("admitted",Json(status.admitted));
  root.set("raw_count",Json(static_cast<unsigned long long>(status.raw_count)));
  root.set("typed_count",Json(static_cast<unsigned long long>(status.typed_count)));
  root.set("raw_metadata_only",Json(true));root.set("canonical_admission_census",Json(false));
  root.set("missing_contracts",Json::strings(status.missing_contracts));
  root.set("verified_provenance_negatives",Json::strings(status.verified_provenance_negatives));
  root.set("admission_error",Json(status.admission_error));
  Json families=Json::array();
  for(const auto& family:status.families) {
    Json row=Json::object();row.set("family",Json(family.name));row.set("category",Json(family.category));
    row.set("reason",Json(family.reason));row.set("generation",Json(static_cast<unsigned long long>(family.generation)));
    row.set("words",Json(static_cast<unsigned long long>(family.words)));row.set("typed_capture",Json(family.typed_capture));
    families.push(std::move(row));
  }
  root.set("families",families);
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(),ec);
  if(ec){error="cannot create Native Root diagnostic directory: "+ec.message();return false;}
  const auto text=root.dump()+"\n";
  return emucap_producer::write_file_atomic(path,std::vector<uint8_t>(text.begin(),text.end()),error);
}
bool test_provenance_rejections(uint64_t generation,const std::function<bool()>& frozen,
    const observe::Partial& current,std::vector<std::string>& verified,std::string& error) {
  verified.clear();
  for(unsigned test=0;test<3;++test) {
    observe::Partial probe;
    probe.capture_generation=current.capture_generation;
    probe.capture_serial=current.capture_serial;probe.capture_complete=true;
    probe.fxo_types=current.fxo_types;
    probe.own_fields_status=current.own_fields_status;probe.service_status=current.service_status;
    if(test==0)probe.capture_generation=generation==1?2:generation-1;
    if(test==1)probe.capture_serial=0;
    if(test==2)probe.capture_complete=false;
    Status rejected;rejected.admitted=true;rejected.families.push_back({});
    std::string why;
    if(capture(generation,frozen,probe,rejected,why)||rejected.admitted||!rejected.families.empty()||
       why.find("capture provenance")==std::string::npos) {
      error="Native Root provenance negative did not reject atomically";return false;
    }
    verified.push_back(test==0?"stale_generation":test==1?"zero_serial":"incomplete_capture");
  }
  error.clear();return true;
}
}
