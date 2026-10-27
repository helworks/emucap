// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_diagnostic_identity.h"
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>
namespace emucap_rpcs3 {class PauseCoordinator;}
namespace emucap_rpcs3::admission_observer {
struct Proof {std::string family;uint64_t generation=0,words=0;bool complete=false;};
struct Result {
  bool admitted=false;
  uint64_t raw_count=0;
  std::vector<std::string> canonical_families;
  std::vector<Proof> proofs;
  std::vector<diagnostic_identity::Receipt> diagnostics; // Identity/layout metadata, never logged flags.
  std::string failure;
};
struct Guard {
  const PauseCoordinator* coordinator=nullptr;
  uint64_t generation=0;
  bool all_writers_excluded=false,idm_lifetimes=false,fxo_lifetimes=false;
  // Native is_init() alone also accepts reset-only storage. Its begin() does
  // not skip the null sentinel. Caller must retain an ACTUAL completed FXO
  // lifecycle with at least one created entry, not infer this from a snapshot.
  bool fxo_created_entries=false;
  // Mandatory throughout inventory, typed proofs and publication. Confirms the
  // actual IDM/FXO/code/provider/coordinator lifetimes, writer exclusion and
  // nonempty created-entry witness held for this generation. Must not service
  // work or release leases. Direct actual checks bracket every invocation.
  std::function<bool(uint64_t,std::string&)> verify_retained;
  // Actual native descriptor providers; explicit so EACH call is guarded.
  // No name/size/hash-based reconstruction and no generic registry callback.
  std::array<diagnostic_identity::Provider,2> diagnostic_providers{};
};
// True IFF the real policy admits the complete native iterator census. Policy
// rejection publishes a fresh admitted=false census with explicit failure/error;
// guard/identity/exception failures clear all census data. Never keeps an old
// admission. No projected proof is inferred; caller must supply typed captures.
bool capture(const Guard&,std::span<const Proof>,Result&,std::string& error);
}
