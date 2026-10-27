// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
struct user_info_manager;
struct browser_info;
template<std::uint32_t> struct SysutilEventStatus;
namespace emucap_rpcs3::ui_state {
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool all_writers_excluded=false;
  // Independently prove no queued external UI callable/dialog/menu work and
  // pin all FXO/UI/file/loader/teardown writers through return. A generic
  // sleeping-worker acknowledgement does not establish this condition.
  bool external_ui_idle=false;
};
struct View {
  bool user_present=false,enable_overlay=false,dialog_opened=false;
  bool browser_present=false;
  std::uint32_t browser_callback=0,browser_userdata=0;
  bool menu_present=false,menu_active=false;
  bool operator==(const View&) const=default;
};
struct State {
  std::vector<std::pair<std::string,std::uint64_t>> words;
  bool operator==(const State&) const=default;
};
bool valid_boundary(const FrozenBoundary&,std::string&);
// Field projection only; aggregate native capture also checks actual sysutil
// opaque queues and detached callback frames. It must accompany admission.
bool project(const View&,const FrozenBoundary&,State&,std::string&);
// Exact native const field readers. Caller retains the frozen lease, and the
// browser reader additionally requires the real browser mutex held for read.
struct NativeAccess {
  static bool user(const ::user_info_manager&,const FrozenBoundary&,View&,std::string&);
  static bool browser(const ::browser_info&,const FrozenBoundary&,View&,std::string&);
  static bool menu(const ::SysutilEventStatus<305>&,const FrozenBoundary&,View&,std::string&);
};
// Defined at EOF in actual defining TUs. Absence is observed without init/get.
bool observe_user(const FrozenBoundary&,View&,std::string&);
bool observe_browser(const FrozenBoundary&,View&,std::string&);
bool observe_menu(const FrozenBoundary&,View&,std::string&);
bool capture(const FrozenBoundary&,State&,std::string&);
}
