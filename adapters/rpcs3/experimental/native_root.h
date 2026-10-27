// Native Root coverage diagnostics; unknown contracts never publish witnesses.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
namespace emucap_rpcs3::observe { struct Partial; }
namespace emucap_rpcs3::native_root {
struct Family {
  std::string name, category, reason;
  uint64_t generation=0, words=0;
  bool typed_capture=false;
};
struct Status {
  uint64_t generation=0, capture_serial=0, raw_count=0, typed_count=0;
  bool attempted=false, admitted=false;
  std::vector<Family> families;
  std::vector<std::string> missing_contracts;
  std::vector<std::string> verified_provenance_negatives;
  std::string admission_error;
};
// Observes the existing same-generation projection results, not Native objects.
// The strict admission observer is invoked with UNKNOWN global writer/lifetime
// contracts until an actual retained Root lease is implemented. Return true
// means a valid diagnostic was published, never that Root was admitted.
bool capture(uint64_t generation,const std::function<bool()>& frozen,
             const observe::Partial&,Status&,std::string& error);
bool write_trace(const Status&,uint64_t tick,uint64_t actor,uint64_t sequence,
                 const std::string& path,std::string& error);
// Explicit private Native diagnostic: exercise the real consumer under a valid
// held boundary with stale/incomplete origin metadata. No Guest mutation.
bool test_provenance_rejections(uint64_t,const std::function<bool()>&,
    const observe::Partial&,std::vector<std::string>& verified,std::string& error);
}
