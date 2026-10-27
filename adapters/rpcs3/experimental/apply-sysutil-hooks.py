#!/usr/bin/env python3
"""Pure sysutil callback projection and active-native-frame guard, /tmp only."""
from pathlib import Path
import argparse,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
BODY=r'''
// EMUCAP_SYSUTIL_CAPTURE_BEGIN
namespace emucap_rpcs3::sysutil {
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view;view.callback_id_assigner=g_sysutil_callback_id_assigner.load();
  view.active_dispatch_calls=active_dispatches();
  view.present=g_fxo->is_init<sysutil_cb_manager>();
  if(view.present) {
    const auto& source=g_fxo->get<sysutil_cb_manager>();
    static_assert(std::tuple_size_v<decltype(source.dispatchers)> == 32);
    static_assert(std::extent_v<decltype(source.callbacks)> == 4);
    for(std::size_t i=0;i<view.dispatchers.size();++i) {
      const auto value=source.dispatchers[i].load();
      view.dispatchers[i]={value.event_code,value.func_addr};
    }
    for(std::size_t i=0;i<view.callbacks.size();++i) {
      const auto value=source.callbacks[i].load();
      view.callbacks[i]={value.callback.addr(),value.user_data.addr()};
    }
    view.registered_pending=static_cast<bool>(source.registered);
    view.draw_started=source.draw_cb_started.load();view.read_counter=source.read_counter.load();
    if(source.registered_callbacks_abort_handles.size()>4096){error="sysutil abort handle inventory exceeds bound";return false;}
    for(const auto& queue:source.registered_callbacks_abort_handles)
      view.abort_queues.push_back(static_cast<bool>(queue));
  }
  return project(view,b,output,error);
}
}
// EMUCAP_SYSUTIL_CAPTURE_END
'''
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('sysutil overlay must be under /tmp outside native checkout')
    assert subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()==PIN
    relative='Emu/Cell/Modules/cellSysutil.cpp';target=destination/relative
    text=(target if target.exists() else source/'rpcs3'/relative).read_text()
    edits=[('#include "stdafx.h"','#include "stdafx.h"\n#include "emucap_rpcs3_sysutil.h"'),
           ('error_code cellSysutilCheckCallback(ppu_thread& ppu)\n{',
            'error_code cellSysutilCheckCallback(ppu_thread& ppu)\n{\n\temucap_rpcs3::sysutil::DispatchCall emucap_sysutil_dispatch_call;')]
    for old,new in edits:
        if new not in text:
            assert text.count(old)==1,(relative,old)
            text=text.replace(old,new)
    if BODY not in text:
        assert 'EMUCAP_SYSUTIL_CAPTURE_BEGIN' not in text,'conflicting sysutil overlay'
        text+=BODY
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or target.read_text()!=text:target.write_text(text)
    print('typed sysutil callback/active-frame overlay:',target)
if __name__=='__main__':
    p=argparse.ArgumentParser();p.add_argument('source',type=Path);p.add_argument('destination',type=Path)
    a=p.parse_args();apply(a.source,a.destination)
