#!/usr/bin/env python3
"""Expose the unchanged local HLE marker; pure observer in a /tmp native TU."""
from pathlib import Path
import argparse,hashlib,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
REL='Emu/Cell/PPUModule.cpp'
MARKER_SHA='36e2d6f41d0911a5bbf01a267d57349c32a34d4029bb4ad2a59b06d6eafe3bb6'
INCLUDE='#include "emucap_rpcs3_hle_boot_state.h"\n#include "Emu/savestate_utils.hpp"\n'
EXPOSE='\n\tstatic_assert(sizeof(emucap_rpcs3::hle_boot_state::marker::ExposeLocalType<hle_vars_save>)>0);'
BODY='''
// EMUCAP_HLE_BOOT_BEGIN
namespace emucap_rpcs3::hle_boot_state {
bool observe_native(const FrozenBoundary& b,View& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  using Marker=typename decltype(expose_type(marker::Tag{}))::type;
  const hle_locks_t* locks=g_fxo->is_init<hle_locks_t>()?&g_fxo->get<hle_locks_t>():nullptr;
  const Marker* marker=g_fxo->is_init<Marker>()?&g_fxo->get<Marker>():nullptr;
  View view;
  detail::read_locks(locks,view);detail::read_marker(marker,view);
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}
}
// EMUCAP_HLE_BOOT_END
'''
def declaration(text):
    start=text.index('\tstruct hle_vars_save\n')
    end=text.index('\n\t};',start)+len('\n\t};')
    value=text[start:end]
    if hashlib.sha256(value.encode()).hexdigest()!=MARKER_SHA:raise SystemExit('native HLE marker declaration drift')
    return value
def unpatch(text):
    if text.count(INCLUDE)!=1 or text.count(EXPOSE)!=1 or text.count(BODY)!=1:raise SystemExit('conflicting HLE overlay')
    return text.replace(INCLUDE,'',1).replace(EXPOSE,'',1).replace(BODY,'',1)
def patch(text):
    if BODY in text:
        declaration(unpatch(text));return text
    if 'EMUCAP_HLE_BOOT_' in text or INCLUDE in text:raise SystemExit('partial HLE overlay')
    original=text;marker=declaration(text);anchor='#include "stdafx.h"\n'
    if text.count(anchor)!=1 or text.count(marker)!=1:raise SystemExit('HLE global include/local marker anchor changed')
    text=text.replace(anchor,anchor+INCLUDE,1).replace(marker,marker+EXPOSE,1)+BODY
    if unpatch(text)!=original:raise SystemExit('prior native/Cicero overlay bytes changed')
    return text
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if destination==Path('/tmp') or not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('HLE overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:raise SystemExit('native pin mismatch')
    target=destination/REL
    if not target.resolve().is_relative_to(destination):raise SystemExit('HLE overlay symlink escape')
    before=(target if target.exists() else source/'rpcs3'/REL).read_bytes();after=patch(before.decode()).encode()
    target.parent.mkdir(parents=True,exist_ok=True)
    if not target.exists() or before!=after:target.write_bytes(after)
    print('actual HLE marker ADL exposure and read-only lock observer; prior overlay preserved; /tmp only')
if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
