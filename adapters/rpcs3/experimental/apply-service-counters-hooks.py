#!/usr/bin/env python3
"""Two unchanged local FXO types: ADL-only exposure and const native readers.

Destination is a whole native root under /tmp. Every resolved destination,
including the copied helper header and manifest, is validated before any write.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
HEADER='emucap_rpcs3_service_counters.h'
MANIFEST='service-counters-manifest.json'
DEFINITIONS={
    'rpcs3/Emu/Cell/PPUThread.cpp':('ppu_index','thread_index_allocator',
        '\t\tstruct thread_index_allocator\n\t\t{\n\t\t\tatomic_t<u64> index = 0;\n\t\t};'),
    'rpcs3/Emu/Cell/lv2/sys_config.h':('event_id','service_event_id',
        '\t\tstruct service_event_id\n\t\t{\n\t\t\tatomic_t<u32> next_id = 0;\n\t\t};'),
}
UNITS=('rpcs3/Emu/Cell/PPUThread.cpp','rpcs3/Emu/Cell/lv2/sys_config.cpp','rpcs3/Emu/Cell/lv2/sys_config.h')
INCLUDE='#include "'+HEADER+'" // EMUCAP_SERVICE_COUNTERS_INCLUDE\n'
ANCHORS={
    'rpcs3/Emu/Cell/PPUThread.cpp':'struct save_lv2_tag\n',
    'rpcs3/Emu/Cell/lv2/sys_config.cpp':'LOG_CHANNEL(sys_config);\n',
    'rpcs3/Emu/Cell/lv2/sys_config.h':'#pragma once\n',
}

def reader(which,tag,read):
    return '''
// EMUCAP_SERVICE_COUNTERS_'''+which.upper()+'''_BEGIN
namespace emucap_rpcs3::service_counters {
bool observe_'''+which+'''(const FrozenBoundary& b,View& output,std::string& error) {
  const auto* initial=emucap_rpcs3_pause_coordinator();
  if(!valid_boundary(b,error))return false;
  using Native=typename decltype(expose_type('''+tag+'''::Tag{}))::type;
  const Native* source=g_fxo->try_get<Native>();
  View view=output;
  detail::'''+read+'''(source,view);
  if(emucap_rpcs3_pause_coordinator()!=initial) {
    error="native service counter coordinator changed";return false;
  }
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_SERVICE_COUNTERS_'''+which.upper()+'''_END
'''

BODIES={
    'rpcs3/Emu/Cell/PPUThread.cpp':reader('ppu','ppu_index','read_ppu'),
    'rpcs3/Emu/Cell/lv2/sys_config.cpp':reader('config','event_id','read_config'),
    'rpcs3/Emu/Cell/lv2/sys_config.h':'',
}
# The native checkout already includes its installed Emu/emucap header copy.
# Including the host copy again creates distinct pragma-once identities. The
# readers only compare pointers: a declaration suffices, without either copy.
FORWARD='''
// EMUCAP_SERVICE_COUNTERS_COORDINATOR
namespace emucap_rpcs3 { class PauseCoordinator; }
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator();
'''

def parts(text,relative):
    newline='\r\n' if '\r\n' in text else '\n'
    convert=lambda value:value.replace('\n',newline)
    exposure=None
    if relative in DEFINITIONS:
        tag,native,definition=DEFINITIONS[relative]
        indent=definition[:len(definition)-len(definition.lstrip('\t'))]
        extra='\n'+indent+'static_assert(sizeof(emucap_rpcs3::service_counters::'+tag+'::ExposeLocalType<'+native+'>)>0);'
        exposure=convert(definition),convert(extra)
    body=BODIES[relative]
    suffix=convert(FORWARD+body) if body else ''
    return convert(INCLUDE),convert(ANCHORS[relative]),exposure,suffix

def unpatch(text,relative):
    include,anchor,exposure,suffix=parts(text,relative)
    if text.count(include)!=1:raise SystemExit('conflicting/missing service-counter include')
    if suffix:
        if text.count(suffix)!=1:raise SystemExit('conflicting/missing native service-counter EOF reader')
        text=text.replace(suffix,'',1)
    if exposure:
        definition,extra=exposure
        if text.count(definition+extra)!=1:raise SystemExit('exact local counter exposure changed')
        text=text.replace(definition+extra,definition,1)
    pair=anchor+include if relative.endswith('.h') else include+anchor
    if text.count(pair)!=1:raise SystemExit('service-counter global include anchor changed')
    return text.replace(pair,anchor,1)

def patch(text,relative):
    include,anchor,exposure,suffix=parts(text,relative)
    if include in text:
        unpatch(text,relative)
        return text
    if 'EMUCAP_SERVICE_COUNTERS_' in text:raise SystemExit('partial/conflicting service-counter overlay')
    original=text
    if text.count(anchor)!=1:raise SystemExit('missing/ambiguous native global include anchor')
    text=text.replace(anchor,anchor+include if relative.endswith('.h') else include+anchor,1)
    if exposure:
        definition,extra=exposure
        if text.count(definition)!=1:raise SystemExit('exact local native counter definition changed')
        text=text.replace(definition,definition+extra,1)
    text+=suffix
    if unpatch(text,relative)!=original:raise SystemExit('prior native/overlay bytes not preserved')
    return text

def preflight_path(destination,relative):
    target=destination/relative
    resolved=target.resolve()
    if resolved==destination or not resolved.is_relative_to(destination) or not resolved.is_relative_to(Path('/tmp')):
        raise SystemExit('service-counter destination escapes /tmp overlay: '+relative)
    if resolved.exists() and not resolved.is_file():raise SystemExit('service-counter destination is not a file: '+relative)
    for parent in target.parents:
        if parent.exists() and not parent.is_dir():raise SystemExit('service-counter destination ancestor is not a directory: '+relative)
        if parent==destination:break
    return target,resolved

def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if destination==Path('/tmp') or not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('service-counter overlay must be a separate whole native root under /tmp')
    if destination.exists() and not destination.is_dir():raise SystemExit('service-counter overlay root is not a directory')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    # Phase 1: validate ALL destinations before reading/patching or creating any
    # ancestor. A late unsafe header/manifest must leave earlier targets intact.
    planned={relative:preflight_path(destination,relative) for relative in (*UNITS,HEADER,MANIFEST)}
    resolved=[pair[1] for pair in planned.values()]
    if len(set(resolved))!=len(resolved):raise SystemExit('service-counter resolved destinations alias')
    edits=[];files=[]
    for relative in UNITS:
        target,_=planned[relative];original=source/relative
        before=(target if target.exists() else original).read_bytes()
        after=patch(before.decode(),relative).encode()
        edits.append((target,after))
        files.append(dict(original=str(original),overlay=str(target),original_sha256=hashlib.sha256(original.read_bytes()).hexdigest()))
    header=Path(__file__).resolve().parent.parent/'host'/HEADER
    target,_=planned[HEADER];content=header.read_bytes()
    if target.exists() and target.read_bytes()!=content:raise SystemExit('conflicting service-counter sidecar header')
    edits.append((target,content))
    manifest=dict(pin=PIN,files=files,header=str(target),include_roots=[str(destination/'rpcs3'),str(destination)],
                  data_layout_change=False,scope='two local scalar FXOs; caller retains actual generation/writer/lifetime leases')
    target,_=planned[MANIFEST];content=(json.dumps(manifest,indent=2)+'\n').encode()
    if target.exists() and target.read_bytes()!=content:raise SystemExit('conflicting service-counter manifest')
    edits.append((target,content))
    # Phase 2: every path and every source patch passed. Preserve bytes/mtime on
    # repeated application; preserve unrelated prior and subsequent observers.
    for target,content in edits:
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or target.read_bytes()!=content:target.write_bytes(content)
    print('two native local counter ADL exposures/readers; whole-root /tmp overlay; all destinations preflighted:',destination,flush=True)

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
