#!/usr/bin/env python3
"""Append three const metadata FXO readers; preserve native and prior EOF bytes."""
from pathlib import Path
import argparse,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
EXEC=r'''
bool observe_exec(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view=output;view.exec_present=g_fxo->is_init<game_exec_data>();view.execdata=0;
  if(view.exec_present)view.execdata=g_fxo->get<game_exec_data>().execdata.load();
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
'''
EULA=r'''
bool observe_eula(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view=output;view.eula_present=g_fxo->is_init<sceNpEulaCallbacksRegistered>();
  view.eula_status=0;view.eula_check_registered=view.eula_show_registered=false;
  if(view.eula_present) {
    const auto& source=g_fxo->get<sceNpEulaCallbacksRegistered>();
    view.eula_status=static_cast<std::uint32_t>(source.status.load());
    view.eula_check_registered=source.sceNpEulaCheckEulaStatus_callback_registered.load();
    view.eula_show_registered=source.sceNpEulaShowCurrentEula_callback_registered.load();
  }
  if(view.eula_check_registered||view.eula_show_registered){error="EULA has opaque pending callback work";return false;}
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
'''
TROPHY=r'''
bool observe_trophy(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view=output;view.trophy_present=g_fxo->is_init<current_trophy_name>();view.trophy_name.clear();
  if(view.trophy_present) {
    auto& source=g_fxo->get<current_trophy_name>();
    std::unique_lock lock(source.mtx,std::try_to_lock);
    if(!lock.owns_lock()){error="current trophy name mutex held outside frozen lease";return false;}
    view.trophy_name=source.name;
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
'''
UNITS={'Emu/Cell/Modules/cellGameExec.cpp':('EXEC',EXEC),
       'Emu/Cell/Modules/cellSysutilNpEula.cpp':('EULA',EULA),
       'Emu/Cell/Modules/sceNpTrophy.cpp':('TROPHY',TROPHY)}
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('small metadata overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    for relative,(tag,body) in UNITS.items():
        target=destination/relative;text=(target if target.exists() else source/'rpcs3'/relative).read_text()
        marker='// EMUCAP_SMALL_METADATA_'+tag
        suffix='\n'+marker+'\n#include "emucap_rpcs3_small_metadata.h"\nnamespace emucap_rpcs3::small_metadata {\n'+body+'}\n'
        if suffix not in text:
            assert marker not in text,'conflicting metadata overlay'
            text+=suffix
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or target.read_text()!=text:target.write_text(text)
    print('three typed small metadata readers; EOF only; pinned native classes unchanged')
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args();apply(a.source,a.destination)
