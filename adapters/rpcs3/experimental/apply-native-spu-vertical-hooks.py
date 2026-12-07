#!/usr/bin/env python3
# Exact temporary-only source seams; not an executable admission.
# Channel waits, MFC and HALT escape are still unbound.
from pathlib import Path
import argparse,hashlib,json,subprocess
PIN='2d103407f8715a4feff64012bd2d195878965822'
def _prepare_initial(source,destination):
 source=source.resolve();destination=destination.resolve()
 if not destination.is_relative_to(Path('/tmp')) or source==destination or source in destination.parents:
  raise ValueError('SPU overlay must be under /tmp and outside SDK/cache')
 if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:
  raise ValueError('SPU pin mismatch')
 prepared={};manifest=[]
 def edit(text,old,new):
  if text.count(old)!=1:raise ValueError('missing/ambiguous SPU seam: '+repr(old[:100]))
  return text.replace(old,new,1)
 def load(relative):
  target=destination/relative
  text=(target if target.exists() else source/relative).read_text()
  if 'EMUCAP_SPU_CAUSAL_SEAMS' in text:raise ValueError('SPU hooks already present')
  return text
 include='#include "Emu/emucap/native_spu_execution.h"\n#include "Emu/emucap/native_spu_opcode.h"\n// EMUCAP_SPU_CAUSAL_SEAMS\n'
 failure='emucap_rpcs3::native_scheduler::cancel(); fmt::throw_exception("Native SPU causal binding rejected");'
 common='rpcs3/Emu/Cell/SPUCommonRecompiler.cpp';text=load(common)
 old='\t\tconst u32 op = *reinterpret_cast<const be_t<u32>*>(base + spu.pc);\n\t\tif (table.decode(op)(spu, {op}))\n\t\t\tspu.pc += 4;'
 new='\t\temucap_rpcs3::native_spu_opcode::begin(spu.id);\n'+old+'\n        if (emucap_rpcs3::native_spu_vertical::enabled() && !emucap_rpcs3::native_spu_execution::instruction(spu, emucap_rpcs3::native_spu_opcode::take(spu.id))) { '+failure+' }'
 text=edit(text,old,new);text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n'+include);prepared[common]=text
 interpreter='rpcs3/Emu/Cell/SPUInterpreter.cpp';text=load(interpreter)
 completion='emucap_rpcs3::native_spu_execution::Completion::'
 for old,condition in [
  ('\tconst bool advance_pc = spu.stop_and_signal(op.opcode & 0x3fff);','advance_pc'),
  ('\tconst s64 result = spu.get_ch_value(op.ra);','result >= 0'),
  ('\tconst bool advance_pc = spu.set_ch_value(op.ra, spu.gpr[op.rt]._u32[3]);','advance_pc')]:
  text=edit(text,old,old+'\n\temucap_rpcs3::native_spu_opcode::mark(spu.id, '+condition+' ? '+completion+'completed : '+completion+'retry);')
 text=edit(text,'\treturn spu.stop_and_signal(0x3fff);','\tconst bool completed = spu.stop_and_signal(0x3fff);\n\temucap_rpcs3::native_spu_opcode::mark(spu.id, completed ? '+completion+'completed : '+completion+'retry);\n\treturn completed;')
 text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n'+include);prepared[interpreter]=text
 thread='rpcs3/Emu/Cell/SPUThread.cpp';text=load(thread)
 text=edit(text,'\t, spu_tname(make_single<std::string>(name))\n{\n\tinit_spu_decoder();\n','\t, spu_tname(make_single<std::string>(name))\n{\n'+'    if (emucap_rpcs3::native_spu_vertical::enabled() && g_cfg.core.spu_decoder != spu_decoder_type::_static) fmt::throw_exception("Causal SPU hooks require actual static decoder");\n    if (!emucap_rpcs3::native_spu_execution::reserve(*this)) { '+failure+' }\n\tinit_spu_decoder();\n')
 text=edit(text,'void spu_thread::cpu_task()\n{','void spu_thread::cpu_task()\n{\n    if (!emucap_rpcs3::native_spu_execution::admit(*this)) { '+failure+' }')
 text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n'+include);prepared[thread]=text
 start='rpcs3/Emu/Cell/lv2/sys_spu.cpp';text=load(start)
 old='\t\t\tthread->state -= cpu_flag::stop;\n\t\t\tnotify_threads.threads[++notify_threads.index] = thread.get();'
 text=edit(text,old,'\t\t\tthread->state -= cpu_flag::stop;\n            if (!emucap_rpcs3::native_spu_execution::ready(ppu, *thread)) { '+failure+' }\n\t\t\tnotify_threads.threads[++notify_threads.index] = thread.get();')
 text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n'+include);prepared[start]=text
 cpu='rpcs3/Emu/CPU/CPUThread.cpp';text=load(cpu)
 old='cpu_return();'
 if text.count(old)!=2:raise ValueError('Native cpu_return count changed')
 text=text.replace(old,old+'\n                if (get_class() == thread_class::spu && !emucap_rpcs3::native_spu_execution::after_cpu_return(static_cast<spu_thread&>(*this))) { '+failure+' }')
 text=edit(text,'#include "stdafx.h"\n','#include "stdafx.h"\n#include "Emu/Cell/SPUThread.h"\n'+include);prepared[cpu]=text
 for relative,text in prepared.items():
  target=destination/relative;target.parent.mkdir(parents=True,exist_ok=True);target.write_text(text)
  manifest.append({'relative':relative,'sha256':hashlib.sha256(text.encode()).hexdigest(),'bytes':len(text.encode())})
 return manifest

def _function(text,signature):
 start=text.index(signature);brace=text.index('{',start);end=text.index('\n}\n',brace)
 return start,brace,end,text[brace+1:end]
def _replace_function(text,signature,transform):
 start,brace,end,body=_function(text,signature)
 return text[:brace+1]+transform(body)+text[end:]
def prepare(source,destination):
 manifest=_prepare_initial(source,destination)
 source=source.resolve();destination=destination.resolve()
 paths=[row['relative'] for row in manifest];prepared={}
 for relative in paths:
  path=destination/relative;text=path.read_text()
  text=text.replace('#include "Emu/emucap/native_spu_opcode.h"','#include "Emu/emucap/native_spu_opcode.h"\n#include "Emu/emucap/native_spu_vertical.h"\n#include "Emu/emucap/native_scheduler.h"')
  text=text.replace('emucap_rpcs3::native_scheduler::cancel(); fmt::throw_exception','fmt::throw_exception')
  if relative.endswith('SPUCommonRecompiler.cpp'):
   old='\t\temucap_rpcs3::native_spu_opcode::begin(spu.id);\n'
   start=text.index(old);end=text.index('\n\t}',start)
   # The callback keeps the exact native decoder bool/PC update; completion is
   # marked at real special-op results, never inferred from that bool or PC.
   replacement='''        struct NativeOpcodeContext {
            spu_thread* source;
            const std::remove_reference_t<decltype(table)>* decoder;
            const u8* local_store;
        } context{&spu,&table,base};
        const bool continued=emucap_rpcs3::native_spu_opcode::execute(spu,+[](void* opaque) {
            auto& context=*static_cast<NativeOpcodeContext*>(opaque);
            auto& spu=*context.source;const auto& table=*context.decoder;
            const auto base=context.local_store;
            const u32 op=*reinterpret_cast<const be_t<u32>*>(base+spu.pc);
            emucap_rpcs3::native_spu_vertical::guard_opcode(spu,op);
            if(table.decode(op)(spu,{op}))spu.pc+=4;
        },&context);
        if(!continued) {
            if(spu.is_stopped())break;
            fmt::throw_exception("Native SPU opcode boundary rejected");
        }'''
   text=text[:start]+replacement+text[end:]
   text=text.replace('spu_runtime::g_escape(&spu);','if(emucap_rpcs3::native_spu_vertical::enabled())emucap_rpcs3::native_spu_vertical::reject_escape(spu);\n\t\tspu_runtime::g_escape(&spu);')
  elif relative.endswith('SPUThread.cpp'):
   def ctor(body):
    line='    if (!emucap_rpcs3::native_spu_execution::reserve(*this)) { fmt::throw_exception("Native SPU causal binding rejected"); }\n'
    if body.count(line)!=1:raise ValueError('ordinary body reserve seam changed')
    return body.replace(line,'')
   signature='spu_thread::spu_thread(lv2_spu_group* group,'
   start=text.index(signature);brace=text.index('{',start)
   prefix=text[start:brace]
   old='cpu_thread(idm::last_id<spu_thread>())'
   if prefix.count(old)!=1:raise ValueError('ordinary initializer id seam')
   text=text[:start]+prefix.replace(old,'cpu_thread(emucap_rpcs3::native_spu_vertical::construct_id(idm::last_id<spu_thread>(),group,is_isolated))')+text[brace:]
   text=_replace_function(text,signature,ctor)
   text=_replace_function(text,'s64 spu_thread::get_ch_value(u32 ch)',lambda body:'\n    if(!emucap_rpcs3::native_spu_vertical::before_read(*this,ch))return -1;'+body)
   text=_replace_function(text,'bool spu_thread::set_ch_value(u32 ch, u32 value)',lambda body:'\n    if(!emucap_rpcs3::native_spu_vertical::before_write(*this,ch,value))return false;'+body)
   text=_replace_function(text,'bool spu_thread::stop_and_signal(u32 code)',lambda body:'\n    emucap_rpcs3::native_spu_vertical::guard_stop(*this,code);'+body)
   text=_replace_function(text,'void spu_thread::fast_call(u32 ls_addr)',lambda body:'\n    emucap_rpcs3::native_spu_vertical::guard_fast_call(*this);'+body)
   # Preserve the entire original transfer body byte-for-byte in a NoEH thunk.
   def dma(body):
    prepared['original_dma_body']=body
    return '''
    struct NativeDmaContext {spu_thread* source;const spu_mfc_cmd* command;u8* local;};
    NativeDmaContext context{_this,&args,ls};
    emucap_rpcs3::native_spu_vertical::run_dma(_this,args,ls,+[](void* opaque) {
        auto& context=*static_cast<NativeDmaContext*>(opaque);
        auto* _this=context.source;const spu_mfc_cmd& args=*context.command;u8* ls=context.local;
        // EMUCAP_ORIGINAL_DMA_BODY_BEGIN
'''+body+'''
        // EMUCAP_ORIGINAL_DMA_BODY_END
    },&context);
'''
   text=_replace_function(text,'void spu_thread::do_dma_transfer(spu_thread* _this, const spu_mfc_cmd& args, u8* ls)',dma)
   text=text.replace('spu_runtime::g_escape(this);','if(emucap_rpcs3::native_spu_vertical::enabled())emucap_rpcs3::native_spu_vertical::reject_escape(*this);\n\tspu_runtime::g_escape(this);')
   # If readiness changed despite the side-effect-free precheck, never label a
   # published native channel operation as a retry or block without a binding.
   for signature in ('s64 spu_channel::pop_wait(cpu_thread& spu, bool pop)','bool spu_channel::push_wait(cpu_thread& spu, u32 value, bool push)','std::pair<u32, u32> spu_channel_4_t::pop_wait(cpu_thread& spu, bool pop_value)'):
    def partial(body):
     lines=body.splitlines(True);out=[]
     for line in lines:
      if 'thread_ctrl::wait_on(' in line:out.append('\t\temucap_rpcs3::native_spu_vertical::reject_partial_wait(spu);\n')
      out.append(line)
     return ''.join(out)
    text=_replace_function(text,signature,partial)
  elif relative.endswith('sys_spu.cpp'):
   signature='error_code sys_spu_thread_write_spu_mb('
   def mailbox(body):
    needle='\tspu_channel_op_state state{};'
    if body.count(needle)!=1:raise ValueError('mailbox prepublication seam')
    body=body.replace(needle,'\temucap_rpcs3::native_spu_vertical::mailbox_write_begin(ppu,*thread);\n'+needle)
    needle='\tif (state.notify)'
    if body.count(needle)!=1:raise ValueError('mailbox postpublication seam')
    return body.replace(needle,'\temucap_rpcs3::native_spu_vertical::mailbox_written(ppu,*thread);\n'+needle)
   text=_replace_function(text,signature,mailbox)
   def destroy(body):
    needle='\t\t\t// Deallocate LS'
    if body.count(needle)!=1:raise ValueError('dormant retirement seam')
    return body.replace(needle,'\t\t\temucap_rpcs3::native_spu_vertical::retire(ppu,*thread);\n'+needle)
   text=_replace_function(text,'error_code sys_spu_thread_group_destroy(',destroy)
   def join(body):
    needle='\t\twhile (auto state = +ppu.state)'
    if body.count(needle)!=1:raise ValueError('join wait entry seam')
    body=body.replace(needle,'\t\tif(!emucap_rpcs3::native_spu_vertical::join_wait(ppu))return {};\n'+needle)
    body=body.replace('\t\t\tppu.state.wait(state);','\t\t\tif(emucap_rpcs3::native_spu_vertical::enabled()) {\n\t\t\t\tif(!emucap_rpcs3::native_spu_vertical::join_wait(ppu))return {};\n\t\t\t}else ppu.state.wait(state);')
    return body
   text=_replace_function(text,'error_code sys_spu_thread_group_join(',join)
  elif relative.endswith('CPUThread.cpp'):
   # Static TLS cleanup always runs on thread departure; this hook is after
   # Native VM/counter cleanup and before actual TLS/current CPU identity clears.
   needle='\t\t\ts_cpu_counter--;'
   if text.count(needle)!=1:raise ValueError('actual Native counter cleanup seam')
   text=text.replace(needle,needle+'\n\t\t\temucap_rpcs3::native_spu_vertical::thread_cleanup(*_this);')
   def cpu(body):
    # The earlier static-worker recipe rejects every SPU. Only this sealed
    # opt-in may proceed to the real cpu_task -> Core admission hook below.
    refusal='if (emucap_rpcs3::native_profile::requested() && get_class() == thread_class::spu)'
    if body.count(refusal)!=1:raise ValueError('composed static SPU refusal seam')
    body=body.replace(refusal,refusal[:-1]+' && !emucap_rpcs3::native_spu_vertical::enabled())',1)
    actor='\n\temucap_rpcs3::ThreadActor emucap_actor(get_class() == thread_class::rsx ? nullptr : emucap_rpcs3_pause_coordinator());\n\tif (!emucap_actor) return;'
    if body.count(actor)!=1:raise ValueError('Native ThreadActor EH ownership seam')
    body=body.replace(actor,'')
    return '''
    auto native_body=[this]() {
'''+body+'''
    };
    emucap_rpcs3::native_spu_vertical::run_cpu(*this,+[](void* opaque) {
        (*static_cast<decltype(native_body)*>(opaque))();
    },&native_body);
'''
   text=_replace_function(text,'void cpu_thread::operator()()',cpu)
  prepared[relative]=text
 # Validate source-control invariants before replacing any prepared unit.
 for relative in paths:
  text=prepared[relative]
  if 'native_spu_opcode::begin(' in text or 'native_spu_opcode::take(' in text:
   raise ValueError('NoEH source still owns raw opcode metadata')
  if 'native_spu_opcode::Frame' in text or 'DmaBytes ' in text:
   raise ValueError('NoEH source owns an EH guard')
 for relative in paths:(destination/relative).write_text(prepared[relative])
 body=prepared['original_dma_body']
 return {'units':[{'relative':r,'sha256':hashlib.sha256(prepared[r].encode()).hexdigest()} for r in paths],
  'original_dma_body_sha256':hashlib.sha256(body.encode()).hexdigest(),'native_flags_unchanged':True,
  'guard_ownership':'out-of-line EH adapter; Native bodies remain NoEH',
  'guest_admission':False}
if __name__=='__main__':
 parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
 args=parser.parse_args();print(json.dumps(prepare(args.source,args.destination),indent=2))
