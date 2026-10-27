// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_ui_state.h"
#include "emucap_rpcs3.h"
namespace emucap_rpcs3::ui_state {
namespace {
bool fail(std::string& error,const char* why){error=why;return false;}
void word(State& state,std::string key,std::uint64_t value){state.words.emplace_back(std::move(key),value);}
}
bool valid_boundary(const FrozenBoundary& b,std::string& error){
  const auto* pause=emucap_rpcs3_pause_coordinator();
  if(!b.generation||!b.all_writers_excluded||!b.external_ui_idle||!pause||!pause->is_quiescent(b.generation))
    return fail(error,"UI state requires actual same-generation FXO/CPU/external UI/file/loader/teardown exclusion and external UI idle proof");
  return true;
}
bool project(const View& view,const FrozenBoundary& b,State& output,std::string& error){
  if(!valid_boundary(b,error))return false;
  if(view.dialog_opened||view.menu_active)
    return fail(error,"active native user dialog or external system menu is unsupported");
  if((!view.user_present&&view.enable_overlay)||(!view.browser_present&&(view.browser_callback||view.browser_userdata)))
    return fail(error,"absent UI object cannot carry native state");
  State state;word(state,"schema",0x5549535441544501ull);
  word(state,"user.present",view.user_present);
  if(view.user_present){word(state,"user.enable_overlay",view.enable_overlay);word(state,"user.dialog_opened",view.dialog_opened);}
  word(state,"browser.present",view.browser_present);
  if(view.browser_present){word(state,"browser.callback",view.browser_callback);word(state,"browser.userdata",view.browser_userdata);}
  word(state,"menu.present",view.menu_present);
  if(view.menu_present)word(state,"menu.active",view.menu_active);
  if(!valid_boundary(b,error))return false;
  output=std::move(state);error.clear();return true;
}
}
