#!/usr/bin/env python3
"""Append a typed locked BGM observer after existing sysutil overlays, /tmp only."""
from pathlib import Path
import argparse,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
BODY=r'''
// EMUCAP_BGM_STATE_BEGIN
#include "emucap_rpcs3_bgm_state.h"
#include <shared_mutex>
namespace emucap_rpcs3::bgm_state {
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(!g_fxo->is_init<bgm_manager>())return project(nullptr,nullptr,b,output,error);
  auto& source=g_fxo->get<bgm_manager>();
  std::shared_lock lock(source.mtx,std::try_to_lock);
  if(!lock.owns_lock()){error="BGM manager has an outstanding writer outside frozen lease";return false;}
  return project(&source.status,&source.param,b,output,error);
}
}
// EMUCAP_BGM_STATE_END
'''
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('BGM overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    relative='Emu/Cell/Modules/cellSysutil.cpp';target=destination/relative
    text=(target if target.exists() else source/'rpcs3'/relative).read_text()
    if BODY not in text:
        assert 'EMUCAP_BGM_STATE_BEGIN' not in text,'conflicting BGM overlay'
        text+=BODY
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or target.read_text()!=text:target.write_text(text)
    print('typed BGM state overlay:',target)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args();apply(a.source,a.destination)
