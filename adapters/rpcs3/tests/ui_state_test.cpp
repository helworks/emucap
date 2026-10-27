// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef EMUCAP_UI_NATIVE_TEST
#include "emucap_rpcs3_sysutil.h"
#include <shared_mutex>
#include <unistd.h>
#endif
#include "emucap_rpcs3_ui_state.h"
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
namespace u=emucap_rpcs3::ui_state;
namespace {
unsigned checks=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL ["<<checks<<"] "<<why<<'\n';std::exit(1);}}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
#ifdef EMUCAP_UI_NATIVE_TEST
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
namespace fmt {
[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}
[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}
}
void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native wait notification");}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
int main(){
  g_fxo->reset();
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual frozen native generation");
  u::FrozenBoundary b{generation,true,true};u::State absent,baseline,out;std::string error;
  check(u::capture(b,absent,error),"actual absence capture with native sysutil idle proof");
  check(!g_fxo->is_init<user_info_manager>()&&!g_fxo->is_init<browser_info>()&&!g_fxo->is_init<SysutilMenuOpenStatus>()&&!g_fxo->is_init<sysutil_cb_manager>(),"observation did not construct any native FXO");
  check(g_fxo->init<user_info_manager>()&&g_fxo->init<browser_info>()&&g_fxo->init<SysutilMenuOpenStatus>()&&g_fxo->init<sysutil_cb_manager>(),"fixture explicitly initializes exactly native test objects");
  auto& user=g_fxo->get<user_info_manager>();auto& browser=g_fxo->get<browser_info>();
  auto& menu=g_fxo->get<SysutilMenuOpenStatus>();auto& callbacks=g_fxo->get<sysutil_cb_manager>();
  check(u::capture(b,baseline,error)&&baseline!=absent,"native empty initialized state differs from absence");
  user.enable_overlay=true;
  check(u::capture(b,out,error)&&out!=baseline,"actual atomic overlay policy retained");
  user.enable_overlay=false;browser.system_cb=vm::cast(0xfedcba98);browser.userData=vm::cast(0x80000001);
  check(u::capture(b,out,error)&&out!=baseline,"actual full guest refs retained without dereference");
  {
    std::shared_lock<shared_mutex> lock(browser.mutex,std::try_to_lock);check(lock.owns_lock(),"actual browser read mutex acquired");
    u::View view;const auto& cu=user;const auto& cb=browser;const auto& cm=menu;
    check(u::NativeAccess::user(cu,b,view,error)&&u::NativeAccess::browser(cb,b,view,error)&&u::NativeAccess::menu(cm,b,view,error),"all native field readers accept exact const types");
    check(view.browser_callback==0xfedcba98&&view.browser_userdata==0x80000001&&view.user_present&&view.menu_present,"const snapshot retains both full addresses and presence");
  }
  browser.system_cb=vm::null;browser.userData=vm::null;
  check(u::capture(b,out,error)&&out==baseline&&!user.enable_overlay&&!user.dialog_opened&&!menu.active,"capture leaves native fields unchanged");
  out=baseline;user.dialog_opened=true;
  check(!u::capture(b,out,error)&&out==baseline&&user.dialog_opened,"actual open external dialog rejects without closing it");
  user.dialog_opened=false;menu.active=true;
  check(!u::capture(b,out,error)&&out==baseline&&menu.active,"actual active external menu rejects without changing native API state");
  menu.active=false;
  check(browser.mutex.try_lock(),"actual native browser writer lock acquired without wait");
  check(!u::capture(b,out,error)&&out==baseline,"actual native browser writer contention fails atomically");browser.mutex.unlock();
  check(u::capture(b,out,error)&&out==baseline,"failed observation left real mutex and native values intact");
  unsigned invoked=0;
  // Fixture populates the real queue without waking a nonexistent consumer.
  // The native head/payload are identical; the observer must never notify.
  callbacks.registered.push<false>(sysutil_cb_manager::dispatcher_cb{[&](ppu_thread&)->s32{++invoked;return 0;},{}});
  check(!u::capture(b,out,error)&&out==baseline&&static_cast<bool>(callbacks.registered)&&invoked==0,"actual queued opaque UI closure rejects without pop or callback");
  {
    // Fixture ONLY detaches a native FIFO. Production performs no pop. The
    // real DispatchCall guard models the actual FIRST CheckCallback statement.
    auto detached=callbacks.registered.pop_all();emucap_rpcs3::sysutil::DispatchCall frame;
    check(!callbacks.registered&&static_cast<bool>(detached),"native detached FIFO is invisible to manager head");
    check(!u::capture(b,out,error)&&out==baseline&&invoked==0,"actual active-frame composition rejects a popped local FIFO");
  }
  callbacks.registered_callbacks_abort_handles.emplace_back();
  callbacks.registered_callbacks_abort_handles.back().push<false>(std::make_shared<atomic_t<bool>>(false));
  check(!u::capture(b,out,error)&&out==baseline&&static_cast<bool>(callbacks.registered_callbacks_abort_handles.back()),"retained abort handle rejects even when inactive");
  callbacks.registered_callbacks_abort_handles.clear();
  check(!u::capture({generation,true,false},out,error)&&out==baseline,"unproved external UI queue/dialog idleness rejects");
  check(!u::capture({generation,false,true},out,error)&&out==baseline,"native capture requires complete writer lease");
  check(!u::capture({generation+1,true,true},out,error)&&out==baseline,"native capture requires real current generation");
  check(u::capture(b,out,error)&&out==baseline&&invoked==0,"idle native state recovers without guest callback execution");
  check(pause.resume(generation),"release actual frozen generation");
  check(!u::capture(b,out,error)&&out==baseline,"resumed native capture rejected atomically");
  g_fxo->clear();
  std::cout<<"rpcs3_ui_state native: "<<checks<<" checks PASS\n";
}
#else
int main(){
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto generation=pause.request_pause();
  check(pause.wait_until_quiescent(generation),"actual frozen generation");
  u::FrozenBoundary b{generation,true,true};u::View view;u::State baseline,out;std::string error;
  check(u::project(view,b,baseline,error),"verified absent idle UI states");
  view.user_present=view.browser_present=view.menu_present=true;
  check(u::project(view,b,out,error)&&out!=baseline,"all three native presences retained");
  baseline=out;
  check(u::project(view,b,out,error)&&out==baseline,"repeat idle projection stable");
  view.enable_overlay=true;
  check(u::project(view,b,out,error)&&out!=baseline,"guest overlay policy retained");
  view.enable_overlay=false;view.browser_callback=0xffffffffu;
  check(u::project(view,b,out,error)&&out!=baseline,"full guest callback address retained");
  view.browser_callback=0;view.browser_userdata=0x80000001u;
  check(u::project(view,b,out,error)&&out!=baseline,"full guest userdata address retained");
  view.browser_userdata=0;view.dialog_opened=true;out=baseline;
  check(!u::project(view,b,out,error)&&out==baseline,"active native user dialog unsupported atomically");
  view.dialog_opened=false;view.menu_active=true;
  check(!u::project(view,b,out,error)&&out==baseline,"active external menu unsupported atomically");
  view.menu_active=false;
  check(!u::project(view,{generation,true,false},out,error)&&out==baseline,"unproved external UI idle state rejects");
  check(!u::project(view,{generation,false,true},out,error)&&out==baseline,"all UI writers must be excluded");
  check(!u::project(view,{generation+1,true,true},out,error)&&out==baseline,"generation must be actual current one");
  auto bad=view;bad.user_present=false;bad.enable_overlay=true;
  check(!u::project(bad,b,out,error)&&out==baseline,"absent user object cannot hide policy");
  bad=view;bad.browser_present=false;bad.browser_callback=1;
  check(!u::project(bad,b,out,error)&&out==baseline,"absent browser cannot hide guest refs");
  bad=view;bad.menu_present=false;bad.menu_active=true;
  check(!u::project(bad,b,out,error)&&out==baseline,"absent event object cannot hide active state");
  check(pause.resume(generation),"resume frozen generation");
  check(!u::project(view,b,out,error)&&out==baseline,"resumed UI state rejects");
  std::cout<<"rpcs3_ui_state: "<<checks<<" checks PASS\n";
}
#endif
