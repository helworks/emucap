#!/usr/bin/env python3
"""Compose bounded sys_io Native continuation hooks in a private whole tree."""
from pathlib import Path
import argparse,hashlib,importlib.util,json,subprocess,sys
from overlay_files import TemporaryOverlay
sys.dont_write_bytecode=True
PIN='2d103407f8715a4feff64012bd2d195878965822'
TARGETS=tuple(map(Path,('rpcs3/Emu/Cell/Modules/sys_io_.cpp','rpcs3/Emu/Cell/lv2/sys_event.cpp','rpcs3/Emu/Cell/lv2/sys_ppu_thread.cpp')))
MANIFEST=Path('sysio-continuation-manifest.json')
NS='emucap_rpcs3::sysio_native::'
INCLUDE='#include "sysio_continuation.h" // EMUCAP_SYSIO:include\n'
CONFIG='''
// EMUCAP_SYSIO_CONFIG_HOLD_BEGIN
namespace emucap_rpcs3::sysio_native {
namespace {
class ActualConfigHold final:public ConfigHold {
  std::shared_lock<::shared_mutex> lock_;
  ConfigFields value_;
public:
  bool acquire(::libio_sys_config* source) {
    if(source) {
      lock_=std::shared_lock<::shared_mutex>(source->mtx,std::try_to_lock);
      if(!lock_.owns_lock())return false;
      value_={true,source->init_ctr,source->ppu_id,source->queue_id};
    }
    return true;
  }
  const ConfigFields& fields()const override{return value_;}
};
}
std::unique_ptr<ConfigHold> try_config_hold(std::string& error) {
  auto held=std::make_unique<ActualConfigHold>();
  auto* source=g_fxo->is_init<::libio_sys_config>()?&g_fxo->get<::libio_sys_config>():nullptr;
  if(!held->acquire(source)){error="actual sys_io config mutex busy";return {};}
  error.clear();return held;
}
}
// EMUCAP_SYSIO_CONFIG_HOLD_END
'''
def change(text,old,new,tag):
    marker='// EMUCAP_SYSIO:'+tag+'\n'
    if new in text:
        if text.count(new)!=1:raise SystemExit('ambiguous sys_io continuation hook '+tag)
        return text
    if marker in text or text.count(old)!=1:raise SystemExit('unknown sys_io continuation seam '+tag)
    return text.replace(old,new,1)
def insert(text,seam,addition,tag):
    return change(text,seam,seam+addition+' // EMUCAP_SYSIO:'+tag+'\n',tag)
def event_fields(value):
    return '{'+','.join('std::get<'+str(i)+'>('+value+')' for i in range(4))+'}'
def transform(relative,text):
    text=change(text,'#include "stdafx.h"\n','#include "stdafx.h"\n'+INCLUDE,'include')
    if relative.name=='sys_io_.cpp':
        text=change(text,'sys_event_queue_receive(ppu, queue_id, vm::null, 0)',NS+'receive(ppu, queue_id)','receive-call')
        for delay,retry in ((10000,'false'),(100,'true')):
            old='thread_ctrl::wait_for('+str(delay)+');'
            new='if ('+NS+'enabled()) '+NS+'delay(ppu, '+str(delay)+', '+retry+'); else '+old+' // EMUCAP_SYSIO:delay'+str(delay)
            text=change(text,old,new,'delay'+str(delay))
        text=change(text,'cellPad_NotifyStateChange(arg2, arg3, false)',NS+'notify(ppu, arg2, arg3)','notify')
        tail='\t\t}\n\t}\n\n\tsys_io.notice("config_event_entry():'
        text=change(text,tail,'\t\t}\n\t\telse if ('+NS+'enabled()) '+NS+'skip_notify(ppu); // EMUCAP_SYSIO:skip\n\t}\n\n\tsys_io.notice("config_event_entry():','skip')
        text=insert(text,'\t\tcfg.queue_id = *queue_id;\n','\t\t'+NS+'CreationFrame emucap_sysio_birth(ppu, cfg.queue_id);','birth-frame')
        text=insert(text,'\t\tcfg.ppu_id = static_cast<u32>(*_tid);\n','\t\temucap_sysio_birth.finish(cfg.ppu_id);','birth-finish')
        text=insert(text,'\tsys_io.notice("config_event_entry(): Exited with the following error code: %s", CellError{static_cast<u32>(ppu.gpr[3])});\n','\t'+NS+'finish(ppu);','finish')
        text=insert(text,'\tif (cfg.init_ctr && cfg.init_ctr-- == 1)\n\t{\n','\t\t'+NS+'stopping(ppu, cfg.ppu_id, cfg.queue_id);','stop')
        spec=importlib.util.spec_from_file_location('sysio_libio_definition',Path(__file__).with_name('apply-libio-state-hooks.py'))
        helper=importlib.util.module_from_spec(spec);spec.loader.exec_module(helper)
        if text.count(helper.NATIVE_DEFINITION)!=1:raise SystemExit('actual libio_sys_config definition changed')
        if 'EMUCAP_SYSIO_CONFIG_HOLD_' in text:
            if text.count(CONFIG)!=1:raise SystemExit('conflicting actual sys_io config hold')
        else:text+=CONFIG
        return text
    if relative.name=='sys_ppu_thread.cpp':
        seam='\tppu.check_state();\n\t*thread_id = tid;\n'
        text=change(text,seam,'\t'+NS+'after_ppu_create(ppu, tid); // EMUCAP_SYSIO:birth-created\n'+seam,'birth-created')
        signature='error_code sys_ppu_thread_start(ppu_thread& ppu, u32 thread_id)\n{\n'
        return insert(text,signature,'\t'+NS+'before_ppu_start(ppu, thread_id);','birth-start')
    # First statement: real actor/cut + writer capability BEFORE Native stores.
    text=insert(text,'CellError lv2_event_queue::send(lv2_event event, bool* notified_thread, lv2_event_port* port)\n{\n',
        '\t'+NS+'QueueEffects emucap_sysio_effects(*this, '+event_fields('event')+');','send-entry')
    old='if (!emucap_rpcs3::native_vblank::borrow_queue_mutex(this)) lock.lock();'
    if old in text or '// EMUCAP_SYSIO:send-borrow' in text:
        text=change(text,old,'if (!emucap_sysio_effects.borrows(this) && !emucap_rpcs3::native_vblank::borrow_queue_mutex(this)) lock.lock(); // EMUCAP_SYSIO:send-borrow','send-borrow')
    else:
        text=change(text,'\tstd::lock_guard lock(mutex);\n\n\tif (!exists)',
            '\tstd::unique_lock lock(mutex, std::defer_lock);\n\tif (!emucap_sysio_effects.borrows(this)) lock.lock(); // EMUCAP_SYSIO:send-lock\n\n\tif (!exists)','send-lock')
    send='\t\tstd::tie(ppu.gpr[4], ppu.gpr[5], ppu.gpr[6], ppu.gpr[7]) = event;\n'
    before='\t\temucap_sysio_effects.before_delivery(ppu, '+event_fields('event')+', emucap_rpcs3::sysio_continuation::Delivery::direct); // EMUCAP_SYSIO:direct\n'
    text=change(text,send,before+send,'direct')
    text=insert(text,'\t\tawake(&ppu);\n','\t\temucap_sysio_effects.after_delivery();','direct-complete')
    signature='error_code sys_event_queue_receive(ppu_thread& ppu, u32 equeue_id, vm::ptr<sys_event_t> dummy_event, u64 timeout)\n{\n'
    text=insert(text,signature,'\t'+NS+'QueueEffects emucap_sysio_effects(ppu, equeue_id);','receive-entry')
    receive='const auto queue = idm::get<lv2_obj, lv2_event_queue>(equeue_id, [&, notify = lv2_obj::notify_all_t()]'
    text=change(text,receive,'const auto queue = '+NS+'receive_queue(emucap_sysio_effects, equeue_id, [&, notify = lv2_obj::notify_all_t()]','receive-lookup')
    lock='\t\tstd::lock_guard lock(queue.mutex);\n\n\t\t// "/dev_flash/vsh/module/msmw2.sprx"'
    text=change(text,lock,'\t\tstd::unique_lock lock(queue.mutex, std::defer_lock);\n\t\tif (!emucap_sysio_effects.borrows(&queue)) lock.lock(); // EMUCAP_SYSIO:receive-lock\n\n\t\t// "/dev_flash/vsh/module/msmw2.sprx"','receive-lock')
    pop='\t\tstd::tie(ppu.gpr[4], ppu.gpr[5], ppu.gpr[6], ppu.gpr[7]) = queue.events.front();\n\t\tqueue.events.pop_front();\n'
    text=change(text,pop,'\t\temucap_sysio_effects.before_delivery(ppu, '+event_fields('queue.events.front()')+', emucap_rpcs3::sysio_continuation::Delivery::dequeue); // EMUCAP_SYSIO:dequeue\n'+pop+'\t\temucap_sysio_effects.after_delivery();\n','dequeue')
    # Restrict this seam to the receive function, not other get callbacks.
    start=text.index(signature);end=text.index('\nerror_code sys_event_queue_drain(',start)
    body=text[start:end]
    body=insert(body,'\t});\n\n','\temucap_sysio_effects.release_before_wait();','receive-release')
    return text[:start]+body+text[end:]
def apply(source,destination):
    source=Path(source).resolve();destination=Path(destination).absolute()
    for cursor in (destination,*destination.parents):
        if cursor==Path('/tmp'):break
        if cursor.is_symlink():raise SystemExit('sys_io overlay root/ancestor symlink rejected')
    overlay=TemporaryOverlay(destination,source);overlay.preflight((*TARGETS,MANIFEST))
    if subprocess.check_output(['git','--no-optional-locks','-C',str(source),'rev-parse','HEAD'],text=True).strip()!=PIN:raise SystemExit('native pin mismatch')
    prepared={};units=[]
    for relative in TARGETS:
        original=source/relative;prior=overlay.read_optional(relative)
        if prior is None:prior=original.read_text()
        after=transform(relative,prior);prepared[relative]=after
        units.append({'native':str(original),'overlay':str(destination/relative),
            'prior_sha256':hashlib.sha256(prior.encode()).hexdigest(),'overlay_sha256':hashlib.sha256(after.encode()).hexdigest()})
    prepared[MANIFEST]=json.dumps({'pin':PIN,'units':units,'complete_writer_coverage':False,
        'native_effects_require':'private actual NativeQueueSourceActor + same-frame IDM/FXO + short writer lease',
        'pad_receipt':False,'global_admission':False},indent=2)+'\n'
    changes={p:t for p,t in prepared.items() if overlay.read_optional(p)!=t};overlay.commit(changes)
    print('sys_io per-PPU continuation: three Native TUs, pre-start enrollment; /tmp only')
if __name__=='__main__':
    parser=argparse.ArgumentParser();parser.add_argument('source',type=Path);parser.add_argument('destination',type=Path)
    args=parser.parse_args();apply(args.source,args.destination)
