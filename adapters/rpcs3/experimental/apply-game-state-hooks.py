#!/usr/bin/env python3
"""Pure version/board-storage readers in a layout-preserving /tmp overlay."""
from pathlib import Path
import argparse,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
BODY=r'''
// EMUCAP_GAME_STATE_BEGIN
#include <bit>
namespace emucap_rpcs3::game_state {
struct NativeAccess {
  static bool board(const board_storage& source,const ResolveBacking& resolve,View& view,std::string& error) {
    if(!resolve){error="board storage backing resolver missing";return false;}
    const auto logical=resolve(source.file_path);
    if(!logical){error="board storage references an unregistered backing";return false;}
    const auto value=source.storage.load();
    static_assert(sizeof(value)==16);
    // Native board_storage::read memcpy() returns these exact 16 value bytes.
    view.board=std::bit_cast<std::array<std::uint8_t,16>>(value);
    view.board_written=source.written;view.board_logical_file=*logical;
    return true;
  }
};
bool capture(const FrozenBoundary& b,const ResolveBacking& resolve,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view;view.version_present=g_fxo->is_init<system_sw_version>();
  view.board_present=g_fxo->is_init<board_storage>();
  if(view.version_present)view.version=g_fxo->get<system_sw_version>().version.load();
  if(view.board_present&&!NativeAccess::board(g_fxo->get<board_storage>(),resolve,view,error))return false;
  return project(view,b,output,error);
}
}
// EMUCAP_GAME_STATE_END
'''
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('game state overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    relative='Emu/Cell/lv2/sys_game.cpp';target=destination/relative
    text=(target if target.exists() else source/'rpcs3'/relative).read_text()
    for old,new in [('#include "stdafx.h"','#include "stdafx.h"\n#include "emucap_rpcs3_game_state.h"'),
                    ('struct board_storage\n{\npublic:','struct board_storage\n{\n\tfriend struct emucap_rpcs3::game_state::NativeAccess;\npublic:')]:
        if new not in text:
            assert text.count(old)==1,(relative,old)
            text=text.replace(old,new)
    if BODY not in text:
        assert 'EMUCAP_GAME_STATE_BEGIN' not in text,'conflicting game state overlay'
        text+=BODY
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or target.read_text()!=text:target.write_text(text)
    print('typed system version/board state overlay:',target)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args();apply(a.source,a.destination)
