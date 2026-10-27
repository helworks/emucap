#!/usr/bin/env python3
"""Append typed CPU configuration observers without changing native types."""
from pathlib import Path
import argparse,hashlib,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
UNITS={'Emu/Cell/PPUThread.cpp':('disable_precomp_t','precomp'), 'Emu/Cell/lv2/sys_spu.cpp':('spu_limits_t','spu')}
INCLUDE='#include "emucap_rpcs3_cpu_limits.h"\n'
DECL_SHA={'disable_precomp_t':'d5e32be5f4cb620863b1ae0018390b485944dd1edff2dd59e56512f414f9cd8f', 'spu_limits_t':'6daa764b11d65bef8bbda5283770ab17b950d4cd9853ebd7a13115589c32dee7', 'limits_data':'6f00d7b6b8847bd8b20932f058a2f0a63176fc2278947274b4b32e33c90cfd24'}
def declaration(text,native):
    start=text.index('struct '+native+'\n{');brace=text.index('{',start);depth=0
    for i in range(brace,len(text)):
        depth+=(text[i]=='{')-(text[i]=='}')
        if depth==0:break
    value=text[start:i+2]
    if hashlib.sha256(value.encode()).hexdigest()!=DECL_SHA[native]:raise SystemExit('native CPU limit declaration drift: '+native)
    return value
def body(native,which):
    read=f'detail::read_precomp(source,view);' if which=='precomp' else 'if(!detail::read_spu(source,view,error))return false;'
    return f'''
// EMUCAP_CPU_LIMITS_{which}_BEGIN
namespace emucap_rpcs3::cpu_limits {{
bool observe_{which}(const FrozenBoundary& b,View& output,std::string& error) {{
  if(!valid_boundary(b,error))return false;
  const ::{native}* source=g_fxo->is_init<::{native}>()?&g_fxo->get<::{native}>():nullptr;
  View view=output;{read}
  if(!valid_boundary(b,error))return false;
  output=std::move(view);error.clear();return true;
}}
}}
// EMUCAP_CPU_LIMITS_{which}_END
'''
def unpatch(text,relative):
    suffix=body(*UNITS[relative])
    if text.count(INCLUDE)!=1 or text.count(suffix)!=1:raise SystemExit('conflicting CPU limits overlay')
    return text.replace(INCLUDE,'',1).replace(suffix,'',1)
def patch(text,relative):
    suffix=body(*UNITS[relative]);anchor='#include "stdafx.h"\n'
    declaration(text,UNITS[relative][0])
    if suffix in text:
        unpatch(text,relative);return text
    if 'EMUCAP_CPU_LIMITS_' in text or INCLUDE in text or text.count(anchor)!=1:raise SystemExit('partial/changed CPU limits overlay')
    original=text;text=text.replace(anchor,anchor+INCLUDE,1)+suffix
    if unpatch(text,relative)!=original:raise SystemExit('prior native observer bytes changed')
    return text
def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if destination==Path('/tmp') or not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:raise SystemExit('CPU limits overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:raise SystemExit('native pin mismatch')
    edits=[]
    for relative in UNITS:
        target=destination/relative
        if not target.resolve().is_relative_to(destination):raise SystemExit('CPU limits overlay symlink escape')
        before=(target if target.exists() else source/'rpcs3'/relative).read_bytes()
        edits.append((target,before,patch(before.decode(),relative).encode()))
    for target,before,after in edits:
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or before!=after:target.write_bytes(after)
    print('two typed CPU limits observers; unchanged native definitions/prior overlays; /tmp only')
if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
