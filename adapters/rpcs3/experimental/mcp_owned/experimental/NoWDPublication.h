// EXTERNAL companion only: retained NoWD diagnostic, never a Root witness.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#if !defined(__cpp_exceptions)
#error NoWDPublication requires the reviewed exception-enabled bridge command
#endif
#include "native_watchdog_profile.h"
#include "emucap_rpcs3_observation_guard.h"
#include <atomic>
#include <thread>
#include <utility>

// The SDK instantiation includes its real RSXThread.h before this header.
// The generic envelope itself needs no Native renderer definition/effects.
namespace rsx {class thread;thread* get_current_renderer();}

namespace emucap_rpcs3::nowd_publication {
namespace detail {
// The dependent core permits instrumented envelope tests without constructing
// Native objects. Production alias below fixes Cut/Guard/Lease/Acquire types.
template<class Cut,class DirectGuard,class Lease,class Acquire> class Publication {
  const Cut& cut_;
  const observe::Partial& source_;
  DirectGuard& direct_;
  const observe::IdentityOrigin origin_;
  const uint64_t generation_,serial_;
  const bool exact_;
  const std::thread::id owner_=std::this_thread::get_id();
  std::atomic<bool> revoked_{false};
  bool attempted_=false,ready_=false,busy_=false;
  Lease lease_;
  private_watchdog::ReceiptV1 receipt_;
  bool reject(std::string& error,const char* why) {revoked_=true;error=why;return false;}
  template<class Action> bool invoke(Action&& action,std::string& error) {
    if(busy_)return reject(error,"NoWD publication callback reentered");
    if(!actual(error))return false;
    bool accepted=false,threw=false;busy_=true;
#if defined(__cpp_exceptions)
    try {
#endif
      accepted=action();
#if defined(__cpp_exceptions)
    }catch(...){threw=true;}
#endif
    busy_=false;
    const bool retained=actual(error); // POST even false/throw, no Raw dependency
    if(threw)return reject(error,"NoWD publication callback threw");
    if(!accepted||!retained)return reject(error,"NoWD publication callback/physical hold rejected");
    return true;
  }
public:
  // Caller FIRST validates cut.actual(source.identity_origin) before creating
  // its DirectGuard: that guard's constructor resolves the actual renderer.
  // This constructor only binds references/metadata; it performs no FXO lookup.
  Publication(const Cut& cut,const observe::Partial& source,DirectGuard& direct)
    :cut_(cut),source_(source),direct_(direct),origin_(source.identity_origin),
     generation_(source.capture_generation),serial_(source.capture_serial),exact_(source.exact_identity_complete){}
  Publication(const Publication&)=delete;Publication&operator=(const Publication&)=delete;
  Publication(Publication&&)=delete;Publication&operator=(Publication&&)=delete;
  bool actual(std::string& error) {
    // Owner check precedes ALL borrowed source/cut/guard/lease access.
    if(owner_!=std::this_thread::get_id())return reject(error,"NoWD publication belongs to another thread");
    if(revoked_) {error="NoWD publication revoked";return false;}
    // Reader/IDM physical proof BEFORE the guard can resolve FXO endpoints.
    if(!cut_.actual(origin_,error)||!direct_.actual(error)||!cut_.actual(origin_,error)) {
      revoked_=true;return false;
    }
    const auto& o=source_.identity_origin;
    if(!generation_||!serial_||!exact_||!source_.capture_complete||
       source_.capture_generation!=generation_||source_.capture_serial!=serial_||source_.exact_identity_complete!=exact_||
       origin_.generation!=generation_||origin_.serial!=serial_||!origin_.reader||!origin_.idm_lock||
       o.generation!=origin_.generation||o.serial!=origin_.serial||o.reader!=origin_.reader||o.idm_lock!=origin_.idm_lock)
      return reject(error,"NoWD complete Partial mode/origin changed");
    return true;
  }
  bool acquire(const std::function<bool()>& frozen,std::string& error) {
    if(!actual(error))return false;
    if(attempted_)return reject(error,"NoWD publication acquisition is single-use");
    attempted_=true;
    if(!invoke([&]{return direct_.check(error);},error))return false;
    if(!invoke([&]{return Acquire::hold(cut_,origin_,frozen,lease_,error);},error))return false;
    private_watchdog::ReceiptV1 candidate;
    if(!invoke([&]{return lease_.snapshot(candidate,error);},error))return false;
    if(candidate.generation!=generation_||candidate.serial!=serial_||!candidate.birth_epoch||candidate.words.empty())
      return reject(error,"NoWD actual class snapshot is missing/foreign");
    receipt_=std::move(candidate);ready_=true;return actual(error);
  }
  bool bound(const Cut& cut,const observe::Partial& source,std::string& error) {
    if(!actual(error))return false;
    if(!ready_)return reject(error,"NoWD publication has no acquired class snapshot");
    if(&cut!=&cut_||&source!=&source_)return reject(error,"NoWD publication bound to different physical cut/Partial");
    return true;
  }
  bool bound(const native_root::Status& status,std::string& error) {
    if(!actual(error))return false;
    if(!ready_)return reject(error,"NoWD Root binding has no acquired class snapshot");
    if(status.generation!=generation_||status.capture_serial!=serial_)
      return reject(error,"NoWD publication belongs to another Root capture");
    return true;
  }
  bool check(std::string& error) {
    if(!actual(error))return false;
    if(!ready_)return reject(error,"NoWD actual class lease/snapshot not acquired");
    return invoke([&]{return direct_.check(error);},error)&&invoke([&]{return lease_.check(error);},error);
  }
  template<class Callback> bool check(Callback&& sibling,const native_root::Status& status,std::string& error) {
    if(!bound(status,error))return false;
    if(!ready_)return reject(error,"NoWD actual class lease missing before sibling callback");
    if(!invoke([&]{return sibling(error);},error))return false;
    // Actual NoWD class callback runs last; metadata/physical POST has no
    // arbitrary callback. All other retained companions must also POST actual.
    return check(error)&&bound(status,error);
  }
  bool diagnostic(private_watchdog::ReceiptV1& output,std::string& error) {
    if(!check(error))return false;
    return invoke([&]{output=receipt_;return true;},error);
  }
  template<class Serialize,class Publish> bool publish(const native_root::Status& status,
      Serialize&& serialize,Publish&& publish,std::string& error) {
    const bool accepted=native_root::publish_retained([&](std::string& why){return check(why)&&bound(status,why);},
        std::forward<Serialize>(serialize),std::forward<Publish>(publish),error);
    // Serializer exceptions are caught by Root. Still observe physical POST
    // before revocation, keeping lease_ held until this outer frame is destroyed.
    if(!accepted){(void)actual(error);revoked_=true;}
    return accepted;
  }
};
struct NativeAcquire {
  static bool hold(const native_root::NativeIdentityCut& cut,const observe::IdentityOrigin& origin,
      const std::function<bool()>& frozen,private_watchdog::ClassLeaseV1& lease,std::string& error) {
    return private_watchdog::try_hold_v1(cut,origin,frozen,lease,error);
  }
};
}
using NativeDirectGuard=observation_guard::Guard<&::rsx::get_current_renderer>;
using NoWDPublication=detail::Publication<native_root::NativeIdentityCut,NativeDirectGuard,
    private_watchdog::ClassLeaseV1,detail::NativeAcquire>;
} // namespace emucap_rpcs3::nowd_publication
