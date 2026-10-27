#!/usr/bin/env python3
"""Explicit future debug-worker idle policy in a /tmp overlay, never active Core."""
from pathlib import Path
import argparse
import hashlib
import json
import re
import subprocess

PIN='2d103407f8715a4feff64012bd2d195878965822'
NS='emucap_rpcs3::debug_workers_idle'
HEADER='#include "emucap_rpcs3_debug_workers_idle.h"\n'
FRIEND='\n\tfriend struct emucap_rpcs3::debug_workers_idle::NativeAccess;'
FORWARD='\nnamespace emucap_rpcs3::debug_workers_idle {struct NativeAccess;}\n'
MARKER='// EMUCAP debug idle exact EOF reader'


def class_bounds(text,name):
    found=list(re.finditer(r'\b(?:class|struct) '+name+r'\b[^;{]*\{',text))
    if len(found)!=1:raise SystemExit('class anchor missing/ambiguous: '+name)
    start=found[0].start();i=found[0].end();depth=1
    while depth:depth+=(text[i]=='{')-(text[i]=='}');i+=1
    return start,i+1,found[0].end()


def native_reader(family):
    native='cpu_profiler' if family=='profiler' else 'gdb_server'
    return f'''
// EMUCAP debug idle exact EOF reader {family}
#include "Emu/IdManager.h"
namespace {{
[[maybe_unused]] const bool emucap_debug_{family}_reader=[] {{
  {NS}::register_reader({NS}::Family::{family},
    +[]({NS}::Words& output,std::string& error) {{
      const bool initialized=g_fxo->is_init();
      const auto* worker=initialized?g_fxo->try_get<{native}>():nullptr;
      if(!worker)return {NS}::project({NS}::Family::{family},initialized,nullptr,{{}},{{}},output,error);
      const auto status={NS}::NativeAccess::state(*worker);
      if(status.state!=static_cast<u32>(thread_state::finished)){{error="debug worker native entry unfinished";return false;}}
      const auto retained={NS}::NativeAccess::{family}(*worker);
      return {NS}::project({NS}::Family::{family},initialized,static_cast<const {'cpu_prof' if family=='profiler' else 'gdb_thread'}*>(worker),status,retained,output,error);
    }});
  return true;
}}();
}}
'''


def profiler_accessor():
    return f'''
{NS}::Retained {NS}::NativeAccess::profiler(const cpu_prof& source) {{
  Retained r; r.idle=!bool(source.registered);r.words.emplace_back("registered_present",bool(source.registered));
  auto stats=[&](const auto& s,const char* name) {{
    const std::string prefix=std::string(name)+".";
    r.idle=r.idle&&s.freq.empty()&&!s.samples&&!s.idle&&!s.reservation_samples&&!s.new_samples;
    r.words.emplace_back(prefix+"freq_count",s.freq.size());r.words.emplace_back(prefix+"samples",s.samples);
    r.words.emplace_back(prefix+"idle",s.idle);r.words.emplace_back(prefix+"reservation_samples",s.reservation_samples);r.words.emplace_back(prefix+"new_samples",s.new_samples);
  }};
  stats(source.all_ppu_threads_info,"ppu");stats(source.all_spu_threads_info,"spu");return r;
}}
'''


def gdb_accessor():
    return f'''
{NS}::Retained {NS}::NativeAccess::gdb(const gdb_thread& source) {{
  Retained r;
  r.idle=source.server_socket==-1&&source.client_socket==-1&&!source.selected_thread&&
    source.continue_ops_thread_id==0&&source.general_ops_thread_id==0&&source.from_breakpoint&&!source.paused&&!source.pausedBy;
  r.words={{{{"server_present",source.server_socket!=-1}},{{"client_present",source.client_socket!=-1}},
    {{"selected_cpu_present",bool(source.selected_thread)}},{{"continue_thread_id",source.continue_ops_thread_id}},
    {{"general_thread_id",source.general_ops_thread_id}},{{"from_breakpoint",source.from_breakpoint}},{{"paused",source.paused}},{{"paused_by",source.pausedBy}}}};
  return r;
}}
'''


def apply(source,destination):
    source,destination=source.resolve(),destination.resolve()
    if not destination.is_relative_to(Path('/tmp')) or destination.parent==Path('/tmp') or source in destination.parents:
        raise SystemExit('use a dedicated /tmp native-root/rpcs3 overlay outside source/cache')
    actual=subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()
    if actual!=PIN:raise SystemExit('native pin mismatch: '+actual)
    # Preserve all existing owner's overlays; unify relative header identities.
    for base,relative in ((source/'rpcs3',destination),(source/'Utilities',destination.parent/'Utilities')):
        for p in base.rglob('*'):
            if not p.is_file() or p.suffix not in ('.h','.hpp','.inl'):continue
            target=relative/p.relative_to(base)
            if not target.resolve().is_relative_to(destination.parent):raise SystemExit('header symlink escape')
            if not target.exists():target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes(p.read_bytes())
    thread=destination.parent/'Utilities/Thread.h';data=thread.read_text()
    if NS+'::NativeAccess' not in data:
        data=data.replace('#pragma once','#pragma once'+FORWARD,1)
        for cls in ('thread_base','named_thread'):
            # named_thread has forward declarations; definition matcher skips ;.
            _,_,pos=class_bounds(data,cls);data=data[:pos]+FRIEND+data[pos:]
        thread.write_text(data)
    header=destination/'Emu/GDB.h';data=header.read_text()
    if NS+'::NativeAccess' not in data:
        data=data.replace('#pragma once','#pragma once'+FORWARD,1)
        _,_,pos=class_bounds(data,'gdb_thread');data=data[:pos]+FRIEND+data[pos:];header.write_text(data)
    for relative in ('Emu/CPU/CPUThread.cpp','Emu/GDB.cpp'):
        target=destination/relative
        if not target.resolve().is_relative_to(destination):raise SystemExit('TU symlink escape')
        data=target.read_text() if target.exists() else (source/'rpcs3'/relative).read_text()
        if MARKER in data:continue
        data=data.replace('#include "stdafx.h"\n','#include "stdafx.h"\n'+HEADER,1)
        if relative.endswith('CPUThread.cpp'):
            _,_,pos=class_bounds(data,'cpu_prof')
            methods=f'''\n\tcpu_prof() noexcept {{{NS}::born({NS}::Family::profiler,this);}}\n\t~cpu_prof() {{{NS}::destroyed({NS}::Family::profiler,this);}}\n'''
            data=data[:pos]+methods+data[pos:]
            start,_,_=class_bounds(data,'cpu_prof')
            anchor='\tvoid operator()()\n\t{';pos=data.index(anchor,start)+len(anchor)
            data=data[:pos]+f'\n\t\tif ({NS}::NativeAccess::entry({NS}::Family::profiler,*this)) return;'+data[pos:]
            for value in ('id','0'):
                pattern=r'^(\t+)g_fxo->get<cpu_profiler>\(\)\.registered\.push\('+value+r'\);$'
                count=len(re.findall(pattern,data,re.M))
                if count!=(2 if value=='id' else 1):raise SystemExit('profiler producer anchors changed')
                data=re.sub(pattern,lambda m:m.group(1)+f'{NS}::profiler_producer(static_cast<const cpu_prof*>(&g_fxo->get<cpu_profiler>()));\n'+m.group(0),data,flags=re.M)
            data+=profiler_accessor()+native_reader('profiler')
        else:
            replacements={
              'gdb_thread::gdb_thread() noexcept\n{':f'gdb_thread::gdb_thread() noexcept\n{{\n\t{NS}::born({NS}::Family::gdb,this);',
              'gdb_thread::~gdb_thread()\n{':f'gdb_thread::~gdb_thread()\n{{\n\t{NS}::destroyed({NS}::Family::gdb,this);',
              'void gdb_thread::operator()()\n{':f'void gdb_thread::operator()()\n{{\n\tif ({NS}::NativeAccess::entry({NS}::Family::gdb,*this)) return;',
              'void gdb_thread::pause_from(cpu_thread* t)\n{':f'void gdb_thread::pause_from(cpu_thread* t)\n{{\n\t{NS}::debug_attempt();'}
            for old,new in replacements.items():
                if data.count(old)!=1:raise SystemExit('GDB lifecycle anchor missing: '+old)
                data=data.replace(old,new,1)
            data+=gdb_accessor()+native_reader('gdb')
        target.parent.mkdir(parents=True,exist_ok=True);target.write_text(data)
    print('debug2 immutable opt-in + typed lifetime/taskq/finished overlays; no activation/Core/wrapper/layout changes')


def function(text,signature):
    start=text.index(signature);i=text.index('{',start)+1;depth=1
    while depth:depth+=(text[i]=='{')-(text[i]=='}');i+=1
    return text[start:i]


def test_unit(source,overlay,here):
    cpu=(overlay/'Emu/CPU/CPUThread.cpp').read_text()
    start,end,_=class_bounds(cpu,'cpu_prof');context=cpu[start:end]
    op=function(context,'\tvoid operator()()')
    first=f'\tvoid operator()()\n\t{{\n\t\tif ({NS}::NativeAccess::entry({NS}::Family::profiler,*this)) return;'
    assert op.startswith(first)
    # Execute exactly the audited first guard; all disabled legacy body entry
    # is fatal in the unit. Full actual body is independently native-TU checked.
    context=context.replace(op,first+'\n\t\tstd::abort();\n\t}',1)
    gdb=(overlay/'Emu/GDB.cpp').read_text()
    gdb_life='\n'.join(function(gdb,s) for s in ('gdb_thread::gdb_thread() noexcept','gdb_thread::~gdb_thread()',
                                                  'void gdb_thread::pause_from(cpu_thread* t)'))
    gdb_op=function(gdb,'void gdb_thread::operator()()')
    guard=f'void gdb_thread::operator()()\n{{\n\tif ({NS}::NativeAccess::entry({NS}::Family::gdb,*this)) return;'
    assert gdb_op.startswith(guard)
    gdb_life+='\n'+guard+'\n\tstd::abort();\n}\n'
    thread=(source/'Utilities/Thread.cpp').read_text()
    signatures=('void thread_base::start()','void thread_base::initialize(void (*error_cb)())',
                'u64 thread_base::finalize(thread_state result_state) noexcept',
                'thread_base::native_entry thread_base::finalize(u64 _self) noexcept',
                'void thread_base::set_name(std::string name)','std::string thread_ctrl::get_name_cached()',
                'thread_base::thread_base(native_entry entry, std::string name) noexcept','thread_base::~thread_base() noexcept',
                'bool thread_base::join(bool dtor) const','void thread_base::notify()',
                'void thread_base::push(shared_ptr<thread_future> task)','void thread_base::exec()')
    parts=[]
    for s in signatures:
        body=function(thread,s)
        if s.startswith(('bool thread_base::join','void thread_base::notify','void thread_base::push','void thread_base::exec')):
            pos=body.index('{')+1
            body=body[:pos]+'\n\tdebug_test_native_touch();\n'+body[pos:]
        parts.append(body)
    lifecycle='\n'.join(parts)
    for s in signatures:
        print('exact native lifecycle',s,'SHA256',hashlib.sha256(function(thread,s).encode()).hexdigest(),flush=True)
    return '''#include "stdafx.h"
#include "Emu/IdManager.h"
#include "Emu/CPU/CPUThread.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/ErrorCodes.h"
#include "Emu/GDB.h"
#include "emucap_rpcs3_debug_workers_idle.h"
#include "util/asm.hpp"
#include <pthread.h>
#include <unistd.h>
#include <sys/resource.h>
#include <cstdlib>
#include <condition_variable>
#include <iostream>
#include <source_location>
#include <cstring>
#include <mutex>
static thread_local bool debug_test_capture_phase=false;
static void debug_test_native_touch(){if(debug_test_capture_phase)std::abort();}
#define closesocket close
LOG_CHANNEL(profiler);
LOG_CHANNEL(sig_log);
thread_local u64 g_tls_fault_all=0,g_tls_fault_rsx=0,g_tls_fault_spu=0,g_tls_wait_time=0,g_tls_wait_fail=0;
thread_local u64 g_tls_access_violation_recovered=umax;
thread_local std::string(*g_tls_log_prefix)()=nullptr;
thread_local DECLARE(thread_ctrl::g_tls_this_thread)=nullptr;
thread_local DECLARE(thread_ctrl::g_tls_error_callback)=nullptr;
thread_local cpu_thread* cpu_thread::g_tls_this_thread=nullptr;
// The only emulation-status INPUT in native join is never reached: every
// fixture teardown first observes real native finished; no Emulator is faked.
namespace {struct TestJoinInput {bool IsStopped() const{return false;}} Emu;}
''' + context+'\nusing cpu_profiler=named_thread<cpu_prof>;\n'+gdb_life+'\n'+profiler_accessor()+gdb_accessor()+\
native_reader('profiler')+native_reader('gdb')+'\n'+lifecycle+'\n'+\
'#include "'+str(here/'debug_workers_idle_test.cpp')+'"\n'


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
