#!/usr/bin/env python3
"""Three typed AVC EOF readers, composing the unchanged actual Sysutil guard."""
from pathlib import Path
import argparse
import hashlib
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
SPECS=(
    ('Emu/Cell/Modules/cellSysutilAvc.cpp','avc_settings','2e3fa57e3e330d5f54fff48f0c7a871efb31a61842af38fe9636d10ff94e0467'),
    ('Emu/Cell/Modules/cellSysutilAvc2.cpp','avc2_settings','dde9d625cc122826464192559d1d56502ac010b713791cfb1b2f7e11fcdc8e77'),
    ('Emu/Cell/Modules/cellCrossController.cpp','cross_controller','4bb0e3dbd6430f15e3bd7ee8935583b7c0c9937e039381a2129096ef6f03e37b'),
)
AVC='''
// EMUCAP_AVC_STATE_AVC_BEGIN
#include "emucap_rpcs3_avc_state.h"
#include <shared_mutex>
namespace emucap_rpcs3::avc_state {
bool NativeAccess::avc(const ::avc_settings& source,const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  std::shared_lock lock(const_cast<shared_mutex&>(source.mutex_cb),std::try_to_lock);
  if(!lock.owns_lock()){error="native AVC callback mutex is busy";return false;}
  View view=output;view.avc={true,source.avc_cb.addr(),source.avc_cb_arg.addr(),source.req_id_cnt.load()};
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
bool observe_avc(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(g_fxo->is_init<avc_settings>())return NativeAccess::avc(g_fxo->get<avc_settings>(),b,output,error);
  View view=output;view.avc={};
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_AVC_STATE_AVC_END
'''
AVC2='''
// EMUCAP_AVC_STATE_AVC2_BEGIN
#include "emucap_rpcs3_avc_state.h"
#include <bit>
#include <shared_mutex>
namespace emucap_rpcs3::avc_state {
bool NativeAccess::avc2(const ::avc2_settings& source,const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  std::shared_lock lock(const_cast<shared_mutex&>(source.mutex_cb),std::try_to_lock);
  if(!lock.owns_lock()){error="native AVC2 callback mutex is busy";return false;}
  if(source.voice_muting_players.size()>65536){error="native AVC2 u16 player set bound exceeded";return false;}
  View view=output;auto& v=view.avc2;v={};v.present=true;
  v.callback=source.avc2_cb.addr();v.argument=source.avc2_cb_arg.addr();
  v.streaming_mode=source.streaming_mode;v.mic_out_stream_sharing=source.mic_out_stream_sharing;
  v.video_stream_sharing=source.video_stream_sharing;v.total_video_bitrate=source.total_video_bitrate;
  v.voice_muting_players.assign(source.voice_muting_players.begin(),source.voice_muting_players.end());
  v.voice_muting=source.voice_muting;v.video_muting=source.video_muting;v.speaker_muting=source.speaker_muting;
  v.speaker_volume_bits=std::bit_cast<std::uint32_t>(source.speaker_volume_level);
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
bool observe_avc2(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(g_fxo->is_init<avc2_settings>())return NativeAccess::avc2(g_fxo->get<avc2_settings>(),b,output,error);
  View view=output;view.avc2={};
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_AVC_STATE_AVC2_END
'''
CROSS='''
// EMUCAP_AVC_STATE_CROSS_BEGIN
#include "emucap_rpcs3_avc_state.h"
namespace emucap_rpcs3::avc_state {
bool NativeAccess::cross(const ::cross_controller& source,const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(source.connection_thread){error="NativeCrossController: every nonnull connection worker is unsupported";return false;}
  View view=output;view.cross={true,false,source.status.load(),source.callback.addr(),source.userdata.addr()};
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
bool observe_cross(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  if(g_fxo->is_init<cross_controller>())return NativeAccess::cross(g_fxo->get<cross_controller>(),b,output,error);
  View view=output;view.cross={};
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_AVC_STATE_CROSS_END
'''
BODIES=(AVC,AVC2,CROSS)


def definition(text,name,expected=None):
    anchor='struct '+name+'\n{'
    if text.count(anchor)!=1:raise SystemExit('missing/ambiguous exact native type: '+name)
    start=text.index(anchor);end=text.index('\n};',start)+len('\n};')
    value=text[start:end]
    if expected and hashlib.sha256(value.encode()).hexdigest()!=expected:
        raise SystemExit('native AVC type declaration drift: '+name)
    return value


def suffix(text,index):
    return BODIES[index].replace('\n','\r\n') if '\r\n' in text else BODIES[index]


def unpatch(text,index):
    addition=suffix(text,index)
    if text.count(addition)!=1:raise SystemExit('conflicting AVC EOF observer')
    return text.replace(addition,'',1)


def patch(text,index):
    _,name,expected=SPECS[index]
    definition(text.replace('\r\n','\n'),name,expected)
    addition=suffix(text,index)
    if addition in text:return text
    if 'EMUCAP_AVC_STATE_' in text:raise SystemExit('conflicting AVC observer insertion')
    result=text+addition
    if unpatch(result,index)!=text:raise SystemExit('native/prior EOF source bytes changed')
    return result


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if destination==Path('/tmp') or not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('AVC overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    edits=[]
    for index,(relative,_,_) in enumerate(SPECS):
        target=destination/relative
        if not target.resolve().is_relative_to(destination):raise SystemExit('AVC overlay symlink escape')
        before=(target if target.exists() else source/'rpcs3'/relative).read_bytes()
        edits.append((target,before,patch(before.decode(),index).encode()))
    if not (destination/'Emu/Cell/Modules/cellSysutil.cpp').resolve().is_relative_to(destination):
        raise SystemExit('Sysutil overlay symlink escape')
    subprocess.run(['python3',str(Path(__file__).with_name('apply-sysutil-hooks.py')),str(source),str(destination)],check=True)
    for target,before,after in edits:
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or before!=after:target.write_bytes(after)
    print('three exact typed AVC EOF observers; actual Sysutil queue/frame guard; /tmp only')


if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
