// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "private_nousb.h"
#include "private_nousb_state.h"
#include "native_root.h"
#include <functional>
#include <memory>
#include <utility>
#include <vector>
namespace emucap_rpcs3::private_nousb {
using WordsV1=std::vector<std::pair<std::string,std::uint64_t>>;
struct ReceiptV1 {
  std::uint64_t birth_epoch=0,generation=0,serial=0;
  bool resources_not_started=false,worker_finished=false,joined=false;
  WordsV1 words;
};
void before_fxo_v1(const void* restore);
bool constructor_v1(void* object);
bool worker_v1(void* object);
bool destructor_v1(void* object);
void reject_external_v1(const char* locus);
// Implemented in the actual hidden USB type's TU; method-only friend exposure.
struct NativeAccessV1;
namespace detail {
BirthStateV1& birth_state_v1();
bool current_binding_v1(BindingV1&,std::string&);
[[noreturn]]void reject_v1(const char*);
void construct_and_join_v1(const BindingV1&);
bool pristine_v1(const void*,WordsV1&,std::string&);
}
// Caller must retain the SAME actual FXO Reader/IDM cut through publication and
// FINAL. No mutex or borrowed reference can transfer to another owner/thread.
class ClassLeaseV1 {
public:
  struct Impl;
private:
  std::unique_ptr<Impl> impl_;
  friend bool try_hold_v1(const native_root::NativeIdentityCut&,const observe::IdentityOrigin&,
      const std::function<bool()>&,ClassLeaseV1&,std::string&);
public:
  ClassLeaseV1();~ClassLeaseV1();
  ClassLeaseV1(const ClassLeaseV1&)=delete;ClassLeaseV1&operator=(const ClassLeaseV1&)=delete;
  ClassLeaseV1(ClassLeaseV1&&)=delete;ClassLeaseV1&operator=(ClassLeaseV1&&)=delete;
  // Collecting-only APIs: physical check has NO arbitrary verifier callback.
  static bool collection_hotplug_v1();
  bool actual_collection_v1(std::string&);
  bool snapshot_collection_v1(ReceiptV1&,std::string&);
  bool check(std::string&);
  bool snapshot(ReceiptV1&,std::string&);
};
bool try_hold_v1(const native_root::NativeIdentityCut&,const observe::IdentityOrigin&,
    const std::function<bool()>&,ClassLeaseV1&,std::string&);
}
