// Contextual class eligibility is borrowed from fixed actual Native Frames.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_root.h"
#include "emucap_rpcs3_fxo_admission.h"
#include <thread>
namespace emucap_rpcs3::fxo_admission {
class ClassContext final {
  friend class native_class_collection::Frames;
  friend bool classify(std::string_view,ClassContext&,uint64_t,uint64_t,Rule&,uint64_t&,std::string&);
  native_class_collection::Frames& frames_;
  const native_root::NativeIdentityCut& cut_;
  const observe::Partial& source_;
  const uint64_t generation_,serial_;
  const std::vector<std::string> census_,raw_;
  const std::thread::id owner_=std::this_thread::get_id();
  bool revoked_=false,checking_=false;
  ClassContext(native_class_collection::Frames& frames,const native_root::NativeIdentityCut& cut,
      const observe::Partial& source):frames_(frames),cut_(cut),source_(source),
      generation_(source.capture_generation),serial_(source.capture_serial),
      census_(source.fxo_types),raw_(source.raw_fxo_types){}
  bool projection(std::string_view,uint64_t,uint64_t,uint64_t&,std::string&);
public:
  ClassContext(const ClassContext&)=delete;ClassContext&operator=(const ClassContext&)=delete;
  ClassContext(ClassContext&&)=delete;ClassContext&operator=(ClassContext&&)=delete;
  bool check(std::string& error);
  bool rows(const native_root::Status&,std::string& error);
};
inline bool classify(std::string_view family,ClassContext& context,uint64_t generation,uint64_t serial,
    Rule& output,uint64_t& words,std::string& error) {
  output=classify(family);words=0;
  if(family!="named_thread<usb_handler_thread>"&&family!="named_thread<watchdog_t>")return true;
  if(!context.projection(family,generation,serial,words,error))return false;
  if(words)output={family,Kind::projected,
    family=="named_thread<usb_handler_thread>"?"NoUSBClass":"NoWDClass",
    "actual collecting schema and same owner/source/cut class Registry leases through FINAL"};
  return true;
}
}
