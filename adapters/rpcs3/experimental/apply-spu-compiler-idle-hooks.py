#!/usr/bin/env python3
"""Two idle SPU compiler candidates: metadata hooks + const SDK friends, /tmp only.

No profile/wrapper change. The required Core pre-FXO birth provider defaults to
UNKNOWN. No SDK fields, inheritance, virtual methods or data layout are added.
"""
from pathlib import Path
import argparse,hashlib,json,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
UNIT='Emu/Cell/SPUCommonRecompiler.cpp'
OWNER_SHA='4f493a32347d11e503a548e706b58ffd5c965ce08269f5af4a76e3ea8e49d96e'
ENTRY_SHA='e55979a6425457debe6f89fc8583fe3ce84631e8c51be2e09c22e9d382a017d7'
CACHE_SHA='bc9225128b6c35bf11bfbfe42f5f5824b812928d0bfde4a75aa8c63e30965ee1'
BASE_SHA='204222a19456357c3e27bd09b730d2458f2aef2227dbc3df0ca3bd3bca46d320'
NAMED_SHA='0592153f30c0e9d5117aec46c176e629b8d6cafca6692ac0bd15fa024a5b2975'
NS='emucap_rpcs3::spu_compiler_idle::'
INCLUDE='#include "emucap_rpcs3_spu_compiler_idle.h" // EMUCAP_SPU_IDLE_INCLUDE\n'
FORWARD='namespace emucap_rpcs3::spu_compiler_idle { struct NativeAccess; } // EMUCAP_SPU_IDLE_FORWARD\n'
FRIEND='\tfriend struct emucap_rpcs3::spu_compiler_idle::NativeAccess; // EMUCAP_SPU_IDLE_FRIEND\n'
CTOR='\tspu_cache() { '+NS+'NativeAccess::cache_born(*this); } // EMUCAP_SPU_IDLE_CACHE_BIRTH'
EDITS=[
 ('spu_cache::spu_cache(const std::string& loc)\n\t: m_file(loc, fs::read + fs::write + fs::create + fs::append)\n{\n}',
  'spu_cache::spu_cache(const std::string& loc)\n\t: m_file(loc, fs::read + fs::write + fs::create + fs::append)\n{\n\t'+NS+'NativeAccess::cache_born(*this); // EMUCAP_SPU_IDLE_FILE_BIRTH\n}'),
 ('spu_cache::~spu_cache()\n{\n}',
  'spu_cache::~spu_cache()\n{\n\t'+NS+'retire('+NS+'Kind::cache,this); // EMUCAP_SPU_IDLE_RETIRE\n}'),
 ('std::deque<spu_program> spu_cache::get()\n{',
  'std::deque<spu_program> spu_cache::get()\n{\n\t'+NS+'WorkScope emucap_idle_work; // EMUCAP_SPU_IDLE_READ_WORK'),
 ('void spu_cache::initialize(bool build_existing_cache)\n{',
  'void spu_cache::initialize(bool build_existing_cache)\n{\n\t'+NS+'WorkScope emucap_idle_work; // EMUCAP_SPU_IDLE_INIT_WORK'),
 ('void spu_cache::add(const spu_program& func)\n{',
  'void spu_cache::add(const spu_program& func)\n{\n\t'+NS+'publication(); // EMUCAP_SPU_IDLE_ADD_PUBLICATION'),
 ('\tg_fxo->get<spu_cache>().precompile_funcs.push(std::move(obj));',
  '\t'+NS+'publication(); // EMUCAP_SPU_IDLE_PAYLOAD_PUBLICATION\n\tg_fxo->get<spu_cache>().precompile_funcs.push(std::move(obj));'),
 ('\t\t// Dependency\n\t\tg_fxo->init<spu_cache>();',
  '\t\t// Dependency\n\t\tg_fxo->init<spu_cache>();\n\t\t'+NS+'NativeAccess::worker_born(*this); // EMUCAP_SPU_IDLE_WORKER_BIRTH'),
 ('\t\tif (g_cfg.core.spu_decoder != spu_decoder_type::llvm)\n\t\t{\n\t\t\treturn;\n\t\t}\n\n\t\twhile (!registered',
  '\t\tif (g_cfg.core.spu_decoder != spu_decoder_type::llvm)\n\t\t{\n\t\t\t'+NS+'NativeAccess::worker_early_return(*this); // EMUCAP_SPU_IDLE_FIRST_RETURN\n\t\t\treturn;\n\t\t}\n\t\t'+NS+'nonidle_worker(this); // EMUCAP_SPU_IDLE_NONIDLE\n\n\t\twhile (!registered'),
 ('\tvirtual spu_function_t compile(spu_program&& _func) override\n\t{\n#ifndef ARCH_X64',
  '\tvirtual spu_function_t compile(spu_program&& _func) override\n\t{\n\t\t'+NS+'publication(); // EMUCAP_SPU_IDLE_COMPILER_PUBLICATION\n#ifndef ARCH_X64'),
]
BODY=r'''
// EMUCAP_SPU_IDLE_READER_BEGIN
#include "emucap_rpcs3_spu_compiler_idle.h"
#include "Emu/Cell/lv2/sys_spu.h"
namespace emucap_rpcs3::spu_compiler_idle {
ProfileReceipt NativeAccess::current_config() {
  ProfileReceipt p;
  p.ppu_decoder=static_cast<std::uint32_t>(g_cfg.core.ppu_decoder.get());
  p.spu_decoder=static_cast<std::uint32_t>(g_cfg.core.spu_decoder.get());
  p.llvm_precompilation=bool(g_cfg.core.llvm_precompilation);
  p.ppu_prof=bool(g_cfg.core.ppu_prof);p.spu_prof=bool(g_cfg.core.spu_prof);p.spu_debug=bool(g_cfg.core.spu_debug);
  return p;
}
void NativeAccess::cache_born(const ::spu_cache& cache) noexcept {born(Kind::cache,&cache,current_config(),bool(cache));}
void NativeAccess::worker_born(const ::spu_llvm& worker) noexcept {born(Kind::llvm_worker,&worker,current_config());}
void NativeAccess::worker_early_return(const ::spu_llvm& worker) noexcept {early_return(&worker,current_config());}
WorkerView NativeAccess::read_worker(const ::named_thread<::spu_llvm>* worker) {
  if(!worker)return {};
  const auto& context=static_cast<const ::spu_llvm&>(*worker);
  const auto state=read_base(base(*worker));
  return {&context,true,state.launched,state.finished,!bool(context.registered),
          context.m_workers.observe()==nullptr,state.tasks_empty};
}
bool capture(const FrozenBoundary& b,State& output,std::string& error) {
  if(!valid_boundary(b,error))return false;
  View view;view.current=NativeAccess::current_config();
  view.cache=NativeAccess::read_cache(g_fxo->try_get<::spu_cache>());
  view.worker=NativeAccess::read_worker(g_fxo->try_get<::named_thread<::spu_llvm>>());
  view.spu_refs_empty=NativeAccess::actor_refs_empty(g_fxo->try_get<id_manager::id_map<named_thread<spu_thread>>>());
  // LV2 groups retain SPU shared_ptrs even outside the live CPU map. Reject
  // the entire group/reference domain; this is not group-state admission.
  view.spu_refs_empty&=NativeAccess::actor_refs_empty(g_fxo->try_get<id_manager::id_map<lv2_spu_group>>());
  static_assert(std::size(spu_thread::g_raw_spu_id)==5);
  view.raw_ids_empty=spu_thread::g_raw_spu_ctr.load()==0;
  for(const auto& id:spu_thread::g_raw_spu_id)view.raw_ids_empty&=id.load()==0;
  view.spu_work_empty=spu_thread::g_spu_work_count.load()==0;
  State state;
  if(!project(view,b,state,error))return false;
  if(view.current!=NativeAccess::current_config()||!valid_boundary(b,error)) {
    if(error.empty())error="native compiler profile changed during idle capture";return false;
  }
  output=std::move(state);error.clear();return true;
}
}
// EMUCAP_SPU_IDLE_READER_END
'''

def once(text,old,new):
    if text.count(new)==1:return text
    if new in text or text.count(old)!=1:raise SystemExit('missing/ambiguous idle source anchor: '+old[:80])
    return text.replace(old,new,1)

def patch_thread(text):
    original=text.replace(FORWARD,'').replace(FRIEND,'')
    for anchor,expected in [('class thread_base\n{',BASE_SHA),('class named_thread final : public Context, result_storage<Context>, thread_base\n{',NAMED_SHA)]:
        start=original.index(anchor);end=original.index('\n};',start)+3
        if hashlib.sha256(original[start:end].encode()).hexdigest()!=expected:raise SystemExit('unknown native thread fields/methods')
    start=original.index('\tu64 entry_point2()\n');end=original.index('\n#if defined(ARCH_X64)',start)
    if hashlib.sha256(original[start:end].encode()).hexdigest()!=ENTRY_SHA:
        raise SystemExit('unknown native named_thread entry/finished path')
    output=once(text,'#pragma once\n','#pragma once\n'+FORWARD)
    for anchor in ('class thread_base\n{\n','class named_thread final : public Context, result_storage<Context>, thread_base\n{\n'):
        output=once(output,anchor,anchor+FRIEND)
    if output.replace(FORWARD,'').replace(FRIEND,'')!=original:raise SystemExit('native Thread.h preservation failed')
    return output

def patch_cache(text):
    original=text.replace(INCLUDE,'').replace(CTOR,'\tspu_cache() = default;')
    start=original.index('class spu_cache\n{');end=original.index('\n};',start)+3
    if hashlib.sha256(original[start:end].encode()).hexdigest()!=CACHE_SHA:raise SystemExit('unknown complete native spu_cache fields/methods')
    shape='\tbool collect_funcs_to_precompile = true;\n\n\tlf_queue<precompile_data_t> precompile_funcs;'
    if original.count('class spu_cache\n{\n\tfs::file m_file;')!=1 or original.count(shape)!=1:
        raise SystemExit('unknown actual spu_cache field shape')
    output=once(text,'#pragma once\n','#pragma once\n'+INCLUDE)
    output=once(output,'\tspu_cache() = default;',CTOR)
    if output.replace(INCLUDE,'').replace(CTOR,'\tspu_cache() = default;')!=original:
        raise SystemExit('native SPURecompiler.h layout/body preservation failed')
    return output

def patch_unit(text):
    original=text
    if BODY in original:original=original.replace(BODY,'',1)
    elif 'EMUCAP_SPU_IDLE_READER_' in original:raise SystemExit('conflicting idle reader')
    for old,new in reversed(EDITS):original=original.replace(new,old,1)
    start=original.index('struct spu_llvm\n{');end=original.index('\n};',start)+3
    if hashlib.sha256(original[start:end].encode()).hexdigest()!=OWNER_SHA:
        raise SystemExit('unknown native spu_llvm fields/constructor/first-return/work path')
    output=text
    for old,new in EDITS:output=once(output,old,new)
    if BODY not in output:output+=BODY
    recovered=output.replace(BODY,'',1)
    for old,new in reversed(EDITS):recovered=recovered.replace(new,old,1)
    if recovered!=original:raise SystemExit('native compiler original/EOF preservation failed')
    return output

def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
        raise SystemExit('compiler idle overlay must be under /tmp outside native checkout')
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
        raise SystemExit('native pin mismatch')
    # Native CPUThread.h uses "../Utilities/Thread.h" via the SDK's rpcs3
    # include root. Mirror that include-root depth, without copying SDK data.
    (destination/'rpcs3').mkdir(parents=True,exist_ok=True)
    files=[]
    for relative,fn in [('Utilities/Thread.h',patch_thread),('rpcs3/Emu/Cell/SPURecompiler.h',patch_cache),('rpcs3/'+UNIT,patch_unit)]:
        original=source/relative
        target=destination/(relative.removeprefix('rpcs3/'))
        if not target.resolve().is_relative_to(destination):raise SystemExit('idle output outside overlay root')
        before=(target if target.exists() else original).read_bytes();after=fn(before.decode()).encode()
        target.parent.mkdir(parents=True,exist_ok=True)
        if not target.exists() or before!=after:target.write_bytes(after)
        files.append(dict(original=str(original),overlay=str(target),original_sha256=hashlib.sha256(original.read_bytes()).hexdigest()))
    # Include resolution in native stdafx must see the method-only Thread.h
    # overlay. Preserve any already composed stdafx instead of replacing it.
    stdafx=destination/'stdafx.h'
    if not stdafx.exists():stdafx.write_bytes((source/'rpcs3/stdafx.h').read_bytes())
    manifest=destination/'spu-compiler-idle-manifest.json'
    data=json.dumps(dict(pin=PIN,files=files,include_roots=[str(destination/'rpcs3'),str(destination)],data_layout_change=False,scope='two idle candidates; trusted birth provider required'),indent=2)+'\n'
    if not manifest.exists() or manifest.read_text()!=data:manifest.write_text(data)
    print('two SPU compiler IDLE candidates; method-only SDK + native birth/first-return metadata:',destination)

if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
