#!/usr/bin/env python3
"""Expose only try-lock ownership of the actual private spu_limits_t mutex.

Compose AFTER existing sys_spu.cpp EOF overlays. No SDK writes, type/layout,
constructor, syscall, ID-map or counter mutation; no include/template gate.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import importlib.util
import sys
sys.dont_write_bytecode=True

PIN='2d103407f8715a4feff64012bd2d195878965822'
RELATIVE='Emu/Cell/lv2/sys_spu.cpp'
LOADER_RELATIVE='Emu/Cell/RawSPUThread.cpp'
LOADER_BODY='''
// EMUCAP_RAW_SPU_LOADERS_V1_BEGIN
#include "raw_spu_lease.h"
namespace emucap_rpcs3::raw_spu_lease::detail {
bool loader_entries_enrolled_v1() { return native_fxo_lifetime::enabled(); }
}
// EMUCAP_RAW_SPU_LOADERS_V1_END
'''
DECL_SHA='6daa764b11d65bef8bbda5283770ab17b950d4cd9853ebd7a13115589c32dee7'
BODY='''
// EMUCAP_RAW_SPU_CLASS_LEASE_V1_BEGIN
#include "raw_spu_lease.h"
namespace emucap_rpcs3::raw_spu_lease::detail {
std::unique_ptr<MutexHold> try_lock_limits_v1(std::string& error) {
  // Caller has ALREADY retained physical FXO and IDM read leases. Never wait
  // here: Native creators/destroyers own limits.mutex BEFORE requesting IDM.
  if(!g_fxo->is_init<::spu_limits_t>()) {
    error="raw-SPU limits family is absent; class ownership unavailable";
    return {};
  }
  auto& actual=g_fxo->get<::spu_limits_t>();
  return try_mutex(actual.mutex,error);
}
}
// EMUCAP_RAW_SPU_CLASS_LEASE_V1_END
'''

def declaration(text):
    start=text.index('struct spu_limits_t\n{')
    brace=text.index('{',start);depth=0
    for end in range(brace,len(text)):
        depth+=(text[end]=='{')-(text[end]=='}')
        if depth==0:break
    value=text[start:end+2]
    if hashlib.sha256(value.encode()).hexdigest()!=DECL_SHA:
        raise SystemExit('actual spu_limits_t definition drift')
    return value

def patch(data):
    text=data.decode();newline='\r\n' if '\r\n' in text else '\n'
    declaration(text.replace('\r\n','\n'))
    suffix=BODY.replace('\n',newline)
    if 'EMUCAP_RAW_SPU_CLASS_LEASE_V1_' in text:
        if text.count(suffix)!=1 or text.count('EMUCAP_RAW_SPU_CLASS_LEASE_V1_')!=2:
            raise SystemExit('conflicting raw-SPU class lease overlay')
        return data
    return data+suffix.encode()

def patch_loaders(data):
    text=data.decode();newline='\r\n' if '\r\n' in text else '\n'
    text=text.replace('\r\n','\n')
    spec=importlib.util.spec_from_file_location('raw_fxo_outer',Path(__file__).with_name('apply-fxo-lifetime-hooks.py'))
    hooks=importlib.util.module_from_spec(spec);spec.loader.exec_module(hooks)
    roots=[]
    for name,argument in (('spu_load_exec','spu_exec_object'),('spu_load_rel_exec','spu_rel_object')):
        text,root=hooks.wrap_outer_root(text,'void '+name+'(const '+argument+'& elf)\n{\n',name+'.raw_class_v1')
        roots.append(root)
    include='#include "native_fxo_lifetime.h"\n'
    if include not in text:
        anchor='#include "stdafx.h"\n'
        if text.count(anchor)!=1:raise SystemExit('missing unique raw-SPU loader include seam')
        text=text.replace(anchor,anchor+include,1)
    if 'EMUCAP_RAW_SPU_LOADERS_V1_' in text:
        if text.count(LOADER_BODY)!=1 or text.count('EMUCAP_RAW_SPU_LOADERS_V1_')!=2:
            raise SystemExit('conflicting raw-SPU loader enrollment')
    else:text+=LOADER_BODY
    return text.replace('\n',newline).encode(),roots

def apply(source,destination):
    source=source.resolve(strict=True)
    destination_absolute=destination.absolute()
    destination=destination.resolve()
    if destination==Path('/tmp') or not destination.is_relative_to('/tmp') or destination==source or source in destination.parents:
        raise SystemExit('raw-SPU lease overlay must be private /tmp, outside SDK')
    # Reject EVERY existing symlink component, including a symlink resolving
    # inside /tmp. Preflight all targets before making any directory/write.
    targets=[destination_absolute/relative for relative in (RELATIVE,LOADER_RELATIVE)]
    manifest=destination_absolute/'raw-spu-lease-manifest.json'
    for path in (destination_absolute,*targets,manifest):
        for component in (path,*path.parents):
            if component.is_symlink():raise SystemExit('raw-SPU lease overlay symlink rejected')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    manifest=destination/'raw-spu-lease-manifest.json';prepared=[];units=[]
    for relative in (RELATIVE,LOADER_RELATIVE):
        target=destination/relative;original=source/'rpcs3'/relative
        before=(target if target.exists() else original).read_bytes()
        after,roots=(patch(before),[]) if relative==RELATIVE else patch_loaders(before)
        prepared.append((target,before,after))
        units.append({'native':str(original),'overlay':str(target),'outer_roots':roots,
            'native_sha256':hashlib.sha256(original.read_bytes()).hexdigest(),
            'overlay_sha256':hashlib.sha256(after).hexdigest()})
    report=json.dumps({'pin':PIN,'units':units,
        'actual_mutex':'spu_limits_t::mutex','acquisition':'try_lock_exclusive',
        'layout_changed':False,'syscalls_changed':False},indent=2)+'\n'
    for target,before,after in prepared:
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or before!=after:target.write_bytes(after)
    if not manifest.exists() or manifest.read_text()!=report:manifest.write_text(report)
    print('actual raw-SPU limits try-lock + two complete loader entry frames; prior overlays preserved; SDK unchanged')

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
