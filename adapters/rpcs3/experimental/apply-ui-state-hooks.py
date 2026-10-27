#!/usr/bin/env python3
"""Read exactly three UI FXOs, composing the existing sysutil idle proof.

All output is a /tmp TU overlay. Native classes/functions stay unchanged;
external dialogs/menu work remain unsupported, not converted to guest errors.
"""
from pathlib import Path
import argparse
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
USER=r'''
// EMUCAP_UI_USER_BEGIN
namespace emucap_rpcs3::ui_state {
bool NativeAccess::user(const user_info_manager& source,const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view=output;view.user_present=true;
  view.enable_overlay=source.enable_overlay.load();view.dialog_opened=source.dialog_opened.load();
  if(view.dialog_opened){error="native user dialog retains unrepresented external UI state";return false;}
  if(!valid_boundary(b,error))return false;
  output=view;error.clear();return true;
}
bool observe_user(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(g_fxo->is_init<user_info_manager>())return NativeAccess::user(g_fxo->get<user_info_manager>(),b,output,error);
  View view=output;view.user_present=view.enable_overlay=view.dialog_opened=false;
  if(!valid_boundary(b,error))return false;
  output=view;error.clear();return true;
}
}
// EMUCAP_UI_USER_END
'''
BROWSER=r'''
// EMUCAP_UI_BROWSER_BEGIN
#include <shared_mutex>
namespace emucap_rpcs3::ui_state {
bool NativeAccess::browser(const browser_info& source,const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view=output;view.browser_present=true;
  view.browser_callback=source.system_cb.addr();view.browser_userdata=source.userData.addr();
  if(!valid_boundary(b,error))return false;
  output=view;error.clear();return true;
}
bool observe_browser(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(g_fxo->is_init<browser_info>()) {
    auto& source=g_fxo->get<browser_info>();
    std::shared_lock<shared_mutex> lock(source.mutex,std::try_to_lock);
    if(!lock.owns_lock()){error="native browser mutex is held outside frozen UI lease";return false;}
    return NativeAccess::browser(source,b,output,error);
  }
  View view=output;view.browser_present=false;view.browser_callback=view.browser_userdata=0;
  if(!valid_boundary(b,error))return false;
  output=view;error.clear();return true;
}
}
// EMUCAP_UI_BROWSER_END
'''
MENU=r'''
// EMUCAP_UI_MENU_BEGIN
#include "emucap_rpcs3_sysutil.h"
namespace emucap_rpcs3::ui_state {
static_assert(CELL_SYSUTIL_SYSTEM_MENU_OPEN==305);
bool NativeAccess::menu(const SysutilEventStatus<305>& source,const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view=output;view.menu_present=true;view.menu_active=source.active.load();
  if(view.menu_active){error="active external system menu is unsupported";return false;}
  if(!valid_boundary(b,error))return false;
  output=view;error.clear();return true;
}
bool observe_menu(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(g_fxo->is_init<SysutilEventStatus<305>>())return NativeAccess::menu(g_fxo->get<SysutilEventStatus<305>>(),b,output,error);
  View view=output;view.menu_present=view.menu_active=false;
  if(!valid_boundary(b,error))return false;
  output=view;error.clear();return true;
}
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  // Actual native callback queue/abort-handle observation plus CheckCallback's
  // FIRST-statement active-frame guard, not an invented "idle" boolean.
  emucap_rpcs3::sysutil::State callbacks;
  if(!emucap_rpcs3::sysutil::capture({b.generation,b.all_writers_excluded},callbacks,error))return false;
  View view;
  if(!observe_user(b,view,error)||!observe_browser(b,view,error)||!observe_menu(b,view,error))return false;
  return project(view,b,output,error);
}
}
// EMUCAP_UI_MENU_END
'''
UNITS=(('Emu/Cell/Modules/cellUserInfo.cpp',USER),
       ('Emu/Cell/Modules/cellWebBrowser.cpp',BROWSER),
       ('Emu/Cell/Modules/cellSysutil.cpp',MENU))


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('UI state overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    # Existing queue reader and FIRST CheckCallback guard are mandatory. This
    # calls its unchanged recipe only on the isolated output tree.
    subprocess.run(['python3',str(Path(__file__).with_name('apply-sysutil-hooks.py')),str(source),str(destination)],check=True)
    for relative,body in UNITS:
        original=source/'rpcs3'/relative;target=destination/relative
        before=(target if target.exists() else original).read_bytes()
        text=before.decode()
        # All native fields are public; our declarations are needed only at
        # EOF. Leave the existing sysutil include/entry anchors contiguous so
        # its unchanged recipe stays idempotent when the overlays compose.
        suffix='\n#include "emucap_rpcs3_ui_state.h"\n'+body
        if suffix not in text:
            marker=body.splitlines()[1]
            if marker in text:raise SystemExit('conflicting UI state overlay')
            text+=suffix
        # No class edits at all. Remove only our EOF suffix to recover the
        # previous native/foreign overlay byte-for-byte.
        if suffix not in before.decode() and text.removesuffix(suffix).encode()!=before:
            raise SystemExit('UI native source preservation failed')
        after=text.encode();target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or target.read_bytes()!=after:target.write_bytes(after)
    print('three typed idle UI FXO readers; actual sysutil queue/frame guard composed; /tmp only')


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
