// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "private_watchdog.h"
#include "private_thread_writer_fence.h"
#include "private_watchdog_state.h"
#include "native_root.h"
#include <functional>
#include <memory>
#include <utility>
#include <vector>
namespace emucap_rpcs3::private_watchdog {
using WordsV1=std::vector<std::pair<std::string,std::uint64_t>>;
struct ReceiptV1 {std::uint64_t generation=0,serial=0,birth_epoch=0;WordsV1 words;};
void before_fxo_v1(const void* restore);
void constructor_v1(void*);
bool worker_v1(void*);
void destructor_v1(void*);
bool abort_v1();
void reject_restart_post_v1();
struct NativeAccessV1;
namespace detail {
 BirthStateV1& state_v1();WriterGateV1& gate_v1();
 [[noreturn]]void reject_v1(const char*);
 bool current_binding_v1(BindingV1&,std::string&);
 void construct_and_join_v1(const BindingV1&);
 bool actual_entry_v1(const void*);
 bool snapshot_actual_v1(const void*,bool finished,WordsV1&,std::string&);
 bool control_pristine_v1(const void*,WordsV1&,std::string&);
 bool abort_actual_v1(const BindingV1&,std::string&);
 const void* object_at_fxo_v1(std::string&);
 bool current_actual_v1(const void*,const BindingV1&,std::string&);
 bool writer_binding_v1(const void*,const BindingV1&,const private_thread_writer_fence::Registry::Token*&,bool,std::string&);
}
class ClassLeaseV1 {
public:struct Impl;
private:
 std::unique_ptr<Impl> impl_;
 friend bool try_hold_v1(const native_root::NativeIdentityCut&,const observe::IdentityOrigin&,const std::function<bool()>&,ClassLeaseV1&,std::string&);
public:
 ClassLeaseV1();~ClassLeaseV1();
 ClassLeaseV1(const ClassLeaseV1&)=delete;ClassLeaseV1&operator=(const ClassLeaseV1&)=delete;
 ClassLeaseV1(ClassLeaseV1&&)=delete;ClassLeaseV1&operator=(ClassLeaseV1&&)=delete;
 bool actual_collection_v1(std::string&);
 bool check(std::string&);bool snapshot(ReceiptV1&,std::string&);
};
bool try_hold_v1(const native_root::NativeIdentityCut&,const observe::IdentityOrigin&,const std::function<bool()>&,ClassLeaseV1&,std::string&);
// The SAME class/FXO/IDM/caller frame stays alive through owned-byte publication.
// No transferable receipt or callback boolean grants this writer exclusion.
template<class Serialize,class Publish> bool publish_v1(ClassLeaseV1& lease,Serialize&& serialize,Publish&& publish,std::string& error) {
 return native_root::publish_retained([&](std::string& e){return lease.check(e);},
     std::forward<Serialize>(serialize),std::forward<Publish>(publish),error);
}
}
