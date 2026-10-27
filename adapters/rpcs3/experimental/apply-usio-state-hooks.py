#!/usr/bin/env python3
"""Append a complete pure USIO-buffer observer in a pinned /tmp TU overlay."""
from pathlib import Path
import argparse,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
BODY=r'''
// EMUCAP_USIO_STATE_BEGIN
#include "emucap_rpcs3_usio_state.h"
namespace emucap_rpcs3::usio_state {
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view;view.present=g_fxo->is_init<usio_memory>();
  if(view.present) {
    const auto& source=g_fxo->get<usio_memory>();
    static_assert(std::tuple_size_v<typename decltype(source.card_data)::value_type> == 64);
    view.backup=source.backup_memory;
    for(const auto& card:source.card_data)view.cards.emplace_back(card);
  }
  return project(view,b,output,error);
}
}
// EMUCAP_USIO_STATE_END
'''
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('USIO overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    relative='Emu/Io/usio.cpp';target=destination/relative
    text=(target if target.exists() else source/'rpcs3'/relative).read_text()
    if BODY not in text:
        assert 'EMUCAP_USIO_STATE_BEGIN' not in text,'conflicting USIO overlay'
        text+=BODY
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or target.read_text()!=text:target.write_text(text)
    print('complete typed USIO-buffer overlay:',target)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args();apply(a.source,a.destination)
