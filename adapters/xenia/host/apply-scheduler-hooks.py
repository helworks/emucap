"""Incremental dispatcher hooks; run after apply-det-hooks.py, without reset."""
from pathlib import Path
import shutil
S = 'emucap_xenia::Scheduler::Global()'
E = 'emucap_xenia::Scheduler::Enabled()'
def edit(rel, old, new, count=1):
    p=Path('src/xenia')/rel;t=p.read_text(encoding='utf-8-sig')
    if new in t:return
    assert t.count(old)==count,(rel,old[:100],t.count(old))
    p.write_text(t.replace(old,new))
def include(rel):
    p=Path('src/xenia')/rel;t=p.read_text(encoding='utf-8-sig')
    h='#include "xenia/app/emucap/emucap_xenia_scheduler.h"\n'
    if h not in t:
        off=t.find('#include ');off=max(off,0);p.write_text(t[:off]+h+t[off:])
def migrate(rel,old,new):
    p=Path('src/xenia')/rel;t=p.read_text(encoding='utf-8-sig')
    if old in t:
        assert t.count(old)==1,(rel,'ambiguous incremental migration')
        p.write_text(t.replace(old,new))
for name in ['emucap_xenia_scheduler.h','emucap_xenia_code_cache.h']:
    origin=Path(__file__).with_name(name);target=Path('src/xenia/app/emucap')/name
    if not target.exists() or origin.read_bytes()!=target.read_bytes():shutil.copyfile(origin,target)
for path in ['kernel/xthread.cc','cpu/processor.cc','cpu/ppc/ppc_hir_builder.cc',
 'cpu/backend/x64/x64_sequences.cc','gpu/command_processor.cc',
 'gpu/command_processor.h','kernel/xboxkrnl/xboxkrnl_threading.cc',
 'kernel/xboxkrnl/xboxkrnl_rtl.cc','base/clock.cc']:include(path)
edit('cpu/hir/opcodes.h','  OPCODE_SOURCE_OFFSET,','  OPCODE_SOURCE_OFFSET,\n  OPCODE_EMUCAP_POLL,')
edit('cpu/hir/opcodes.inl','DEFINE_OPCODE(\n    OPCODE_DEBUG_BREAK,','''DEFINE_OPCODE(
    OPCODE_EMUCAP_POLL,
    "emucap_poll",
    OPCODE_SIG_X,
    OPCODE_FLAG_VOLATILE)

DEFINE_OPCODE(
    OPCODE_DEBUG_BREAK,''')
edit('cpu/hir/hir_builder.h','  void ContextBarrier();','  void ContextBarrier();\n  void EmucapPoll();')
edit('cpu/hir/hir_builder.cc','void HIRBuilder::ContextBarrier() {','''void HIRBuilder::EmucapPoll() {
  AppendInstr(OPCODE_EMUCAP_POLL_info, 0);
}

void HIRBuilder::ContextBarrier() {''')
edit('cpu/ppc/ppc_hir_builder.cc','    SourceOffset(address);',f'    SourceOffset(address);\n    if ({E}) EmucapPoll();')
edit('cpu/backend/x64/x64_sequences.cc','EMITTER_OPCODE_TABLE(OPCODE_SOURCE_OFFSET, SOURCE_OFFSET);','''EMITTER_OPCODE_TABLE(OPCODE_SOURCE_OFFSET, SOURCE_OFFSET);

struct EMUCAP_POLL : Sequence<EMUCAP_POLL, I<OPCODE_EMUCAP_POLL, VoidOp>> {
  static void Emit(X64Emitter& e, const EmitArgType&) {
    // A five-byte cache-local call. The shared thunk charges exactly one
    // reached PPC instruction, including branches, calls, exits and mftb.
    e.call(e.backend()->emucap_poll_thunk());
  }
};
EMITTER_OPCODE_TABLE(OPCODE_EMUCAP_POLL, EMUCAP_POLL);''')
edit('kernel/xthread.cc','  if ((creation_params_.creation_flags & X_CREATE_SUSPENDED) == 0) {',f'''  if ({E} && guest_thread_) {{
    {S}.Register(thread_id_, cpu_index, priority_,
        (creation_params_.creation_flags & X_CREATE_SUSPENDED) == 0);
    {S}.CreateObject(reinterpret_cast<uintptr_t>(this),
        emucap_xenia::Scheduler::ObjectKind::ManualEvent, 0);
  }}
  if ((creation_params_.creation_flags & X_CREATE_SUSPENDED) == 0) {{''')
# Older cache checkouts have the old entry ordering; preserve the tracked fix.
p=Path('src/xenia/kernel/xthread.cc');t=p.read_text()
old='''  // Dispatch any APCs that were queued before the thread was created first.
  DeliverAPCs();

  if (main_thread_ && g_emucap_thread_entry_hook) {
    g_emucap_thread_entry_hook();
  }
'''
if old in t:
    t=t.replace(old,'''  // Dispatch any APCs that were queued before the thread was created first.
  DeliverAPCs();
''')
    a='  // Let the kernel know we are starting.\n  kernel_state()->OnThreadExecute(this);'
    t=t.replace(a,'''  if (main_thread_ && g_emucap_thread_entry_hook) {
    g_emucap_thread_entry_hook();
  }

'''+a,1);p.write_text(t)
edit('kernel/xthread.cc','void XThread::Execute() {',f'void XThread::Execute() {{\n  if ({E}) {S}.Enter(thread_id_);')
edit('kernel/xthread.cc','  kernel_state()->OnThreadExit(this);',f'''  kernel_state()->OnThreadExit(this);
  if ({E}) {{
    if ({S}.HasObject(reinterpret_cast<uintptr_t>(this)))
      {S}.Set(reinterpret_cast<uintptr_t>(this), 1);
    {S}.Exit(thread_id_);
  }}''')
for sig in ['bool Processor::Execute(ThreadState* thread_state, uint32_t address) {',
 'bool Processor::ExecuteRaw(ThreadState* thread_state, uint32_t address) {',
 'uint64_t Processor::Execute(ThreadState* thread_state, uint32_t address,\n                            uint64_t args[], size_t arg_count) {']:
    edit('cpu/processor.cc',sig,sig+'\n  emucap_xenia::ExecutionScope emucap_scope(thread_state->thread_id());')
edit('kernel/xthread.cc','X_STATUS XThread::Resume(uint32_t* out_suspend_count) {',f'''X_STATUS XThread::Resume(uint32_t* out_suspend_count) {{
  if ({E} && guest_thread_) {{
    auto kthread=guest_object<X_KTHREAD>();
    uint32_t previous=kthread->suspend_count;
    if(previous)kthread->suspend_count=previous-1;
    if(out_suspend_count)*out_suspend_count=previous;
    {S}.Ready(thread_id_,kthread->suspend_count==0);
    if(previous==1)thread_->Resume();
    return X_STATUS_SUCCESS;
  }}''')
edit('kernel/xthread.cc','X_STATUS XThread::Suspend(uint32_t* out_suspend_count) {',f'''X_STATUS XThread::Suspend(uint32_t* out_suspend_count) {{
  if ({E} && guest_thread_) {{
    auto kthread=guest_object<X_KTHREAD>();uint32_t previous=kthread->suspend_count;
    if(previous==255)return X_STATUS_UNSUCCESSFUL;
    kthread->suspend_count=previous+1;
    if(out_suspend_count)*out_suspend_count=previous;
    {S}.Ready(thread_id_,false);
    if(GetCurrentThread()==this){S}.Poll(0);
    return X_STATUS_SUCCESS;
  }}''')
edit('kernel/xthread.cc','uint32_t XThread::SelfSuspend() {',f'''uint32_t XThread::SelfSuspend() {{
  if ({E} && guest_thread_){{uint32_t previous=0;Suspend(&previous);return previous;}}''')
edit('kernel/xthread.cc','int32_t XThread::QueryPriority() { return thread_->priority(); }',f'''int32_t XThread::QueryPriority() {{return {E} ? priority_ : thread_->priority();}}''')
edit('kernel/xthread.cc',"  // May be called during thread creation - don't skip if current == new.",f'''  if ({E}) {S}.Configure(thread_id_,cpu_index,priority_);
  // May be called during thread creation - don't skip if current == new.''')
edit('kernel/xthread.cc','void XThread::CheckQuantumAndDecay() {',f'void XThread::CheckQuantumAndDecay() {{\n  if ({E}) return;')
edit('kernel/xthread.cc','  Clock::EmucapAdvance(std::max<uint64_t>(ticks, 1));',f'''  (void)ticks;
  auto& scheduler={S};
  if(!hundred_ns){{scheduler.Yield();return X_STATUS_SUCCESS;}}
  uint32_t status=scheduler.Wait({{}},false,hundred_ns/10+(hundred_ns%10!=0),alertable!=0);
  if(status==emucap_xenia::Scheduler::UserApc){{
    scheduler.ClearAlert(XThread::GetCurrentThread()->thread_id());
    xboxkrnl::xeProcessUserApcs(XThread::GetCurrentThread()->thread_state()->context());return X_STATUS_USER_APC;
  }}''')
edit('base/clock.cc','    return emucap_ticks_.load();',f'    return {S}.Now()*std::max<uint64_t>(guest_tick_frequency_/1000000,1);')
edit('base/clock.cc','  return emucap_ticks_.fetch_add(step) + step;',f'  return {S}.Now()*step;')
edit('gpu/command_processor.cc','  worker_thread_->Create();',f'''  if ({E}) {S}.Register(worker_thread_->thread_id(),0,8,true);
  worker_thread_->Create();''')
edit('gpu/command_processor.cc','void CommandProcessor::WorkerThreadMain() {','''void CommandProcessor::WorkerThreadMain() {
  emucap_xenia::ExecutionScope emucap_worker(worker_thread_->thread_id());''')
edit('gpu/command_processor.cc','''      SCOPE_profile_cpu_i("gpu", "xe::gpu::CommandProcessor::Stall");''',f'''      if ({E}) {{
        PrepareForWait();
        {S}.Await([&] {{
          uint32_t wp=write_ptr_index_.load();
          return !worker_running_ || EmucapHasPendingCalls() ||
              (wp!=0xBAADF00D && wp!=read_ptr_index_);
        }});
        ReturnFromWait();continue;
      }}
      SCOPE_profile_cpu_i("gpu", "xe::gpu::CommandProcessor::Stall");''')
edit('gpu/command_processor.cc','  worker_running_ = false;\n  write_ptr_index_event_->Set();',f'''  worker_running_ = false;
  if ({E}) {S}.Notify();
  write_ptr_index_event_->Set();''')
edit('gpu/command_processor.cc','''    std::unique_lock<std::mutex> lock(emucap_det_mutex_);
    emucap_det_cv_.wait(lock, [&] {
      return !worker_running_ || emucap_det_stalled_ ||
             (emucap_det_read_ == value && write_ptr_index_.load() == value);
    });''',f'''    {S}.Ready(worker_thread_->thread_id());
    {S}.Await([&] {{
      return !worker_running_ || emucap_det_stalled_ ||
             (emucap_det_read_ == value && write_ptr_index_.load() == value);
    }});''')
edit('gpu/pm4_command_processor_implement.h','        EmucapPublishProgress(true);',f'''        EmucapPublishProgress(true);
        {S}.Await([&] {{
          uint32_t observed=value_ref;
          if(is_memory)observed=xenos::GpuSwap(observed,
              static_cast<xenos::Endian>(poll_reg_addr & 3));
          return !worker_running_ || MatchValueAndRef(observed & mask,ref,wait_info);
        }});
        if(!worker_running_)return false;
        continue;''')
edit('kernel/xboxkrnl/xboxkrnl_threading.cc','dword_result_t NtYieldExecution_entry() {\n  xe::threading::MaybeYield();',f'''dword_result_t NtYieldExecution_entry() {{
  if ({E}) {S}.Yield();
  else xe::threading::MaybeYield();''')
edit('kernel/xboxkrnl/xboxkrnl_threading.cc','    uint32_t owner_pcr_be = lock->prcb_of_owner.value;',f'''    if ({E} && {S}.Owns()){{{S}.Yield();continue;}}
    uint32_t owner_pcr_be = lock->prcb_of_owner.value;''')
edit('kernel/xboxkrnl/xboxkrnl_rtl.cc','  while (spin_count--) {',f'  while (spin_count--) {{\n    if ({E}) {S}.Poll();')
edit('kernel/xboxkrnl/xboxkrnl_threading.cc','  thread->thread()->QueueUserCallback([]() {});',f'''  if ({E}) {S}.Alert(thread->thread_id());
  else thread->thread()->QueueUserCallback([]() {{}});''')
for method in ['OnThreadExecute','OnThreadExit']:
    a=f'void KernelState::{method}(XThread* thread) {{\n  auto global_lock = global_critical_region_.Acquire();'
    edit('kernel/kernel_state.cc',a,a+'\n  auto emucap_modules=user_modules_;\n  if (Clock::emucap_deterministic()) global_lock.unlock();')
    p=Path('src/xenia/kernel/kernel_state.cc');text=p.read_text()
    begin=text.index(f'void KernelState::{method}(XThread* thread) {{')
    end=text.index('\n}\n',begin)
    body=text[begin:end].replace('for (auto user_module : user_modules_)','for (auto user_module : emucap_modules)')
    updated=text[:begin]+body+text[end:]
    if updated!=text:p.write_text(updated)
print('scheduler hooks: ok')

# Dispatcher objects are consumed centrally, including atomic WaitAll and stable
# WaitAny index selection. Native event primitives remain for non-guest services.
edit('kernel/xobject.cc','#include "xenia/kernel/xthread.h"','#include "xenia/kernel/xthread.h"\n#include "xenia/kernel/xboxkrnl/xboxkrnl_threading.h"')
for path in ['kernel/xobject.cc','kernel/xevent.cc','kernel/xsemaphore.cc',
             'kernel/xmutant.cc','kernel/xtimer.cc']:include(path)
edit('kernel/xevent.cc','  assert_not_null(event_);',f'''  assert_not_null(event_);
  if ({E}) {S}.CreateObject(reinterpret_cast<uintptr_t>(this),
      manual_reset_ ? emucap_xenia::Scheduler::ObjectKind::ManualEvent
                    : emucap_xenia::Scheduler::ObjectKind::AutoEvent,initial_state);''',2)
edit('kernel/xevent.cc','int32_t XEvent::Set(uint32_t priority_increment, bool wait) {',f'''int32_t XEvent::Set(uint32_t priority_increment, bool wait) {{
  if ({E}) {{
    auto& s={S};auto key=reinterpret_cast<uintptr_t>(this);
    set_priority_increment(priority_increment);auto previous=s.Set(key,1);
    host_signaled_=s.Value(key)!=0;
    guest_object<X_KEVENT>()->header.signal_state=host_signaled_;
    return static_cast<int32_t>(previous);
  }}''')
edit('kernel/xevent.cc','int32_t XEvent::Pulse(uint32_t priority_increment, bool wait) {',f'''int32_t XEvent::Pulse(uint32_t priority_increment, bool wait) {{
  if ({E}) {{
    auto& s={S};auto key=reinterpret_cast<uintptr_t>(this);auto previous=s.Value(key);
    set_priority_increment(priority_increment);s.Pulse(key);host_signaled_=false;
    guest_object<X_KEVENT>()->header.signal_state=0;return static_cast<int32_t>(previous);
  }}''')
edit('kernel/xevent.cc','int32_t XEvent::Reset() {',f'''int32_t XEvent::Reset() {{
  if ({E}) {{
    auto previous={S}.Set(reinterpret_cast<uintptr_t>(this),0);
    host_signaled_=false;guest_object<X_KEVENT>()->header.signal_state=0;
    return static_cast<int32_t>(previous);
  }}''')
edit('kernel/xevent.cc','void XEvent::WaitCallback() {',f'''void XEvent::WaitCallback() {{
  if ({E}) {{
    host_signaled_={S}.Value(reinterpret_cast<uintptr_t>(this))!=0;
    guest_object<X_KEVENT>()->header.signal_state=host_signaled_;return;
  }}''')
edit('kernel/xevent.cc','    if (guest_signaled == host_signaled_) {',f'''    if ({E}) {{
      if(guest_signaled!=host_signaled_){S}.Set(reinterpret_cast<uintptr_t>(this),guest_signaled);
      host_signaled_={S}.Value(reinterpret_cast<uintptr_t>(this))!=0;
      kevent->header.signal_state=host_signaled_;return;
    }}
    if (guest_signaled == host_signaled_) {{''')
edit('kernel/xsemaphore.cc','  return !!semaphore_;',f'''  if ({E}) {S}.CreateObject(reinterpret_cast<uintptr_t>(this),
      emucap_xenia::Scheduler::ObjectKind::Semaphore,host_count_,maximum_count_);
  return !!semaphore_;''',2)
edit('kernel/xsemaphore.cc','''bool XSemaphore::ReleaseSemaphore(int32_t release_count,
                                  int32_t* out_previous_count) {''',f'''bool XSemaphore::ReleaseSemaphore(int32_t release_count,
                                  int32_t* out_previous_count) {{
  if ({E}) {{
    auto& s={S};auto key=reinterpret_cast<uintptr_t>(this);int64_t previous;
    bool success=s.Release(key,release_count,&previous);
    if(out_previous_count)*out_previous_count=static_cast<int32_t>(previous);
    host_count_=static_cast<int32_t>(s.Value(key));
    guest_object<X_KSEMAPHORE>()->header.signal_state=host_count_;return success;
  }}''')
edit('kernel/xsemaphore.cc','void XSemaphore::WaitCallback() {',f'''void XSemaphore::WaitCallback() {{
  if ({E}) {{
    host_count_=static_cast<int32_t>({S}.Value(reinterpret_cast<uintptr_t>(this)));
    guest_object<X_KSEMAPHORE>()->header.signal_state=host_count_;return;
  }}''')
edit('kernel/xsemaphore.cc','    if (guest_count == host_count_) {',f'''    if ({E}) {{
      if(guest_count!=host_count_){S}.Set(reinterpret_cast<uintptr_t>(this),guest_count);
      host_count_=static_cast<int32_t>({S}.Value(reinterpret_cast<uintptr_t>(this)));
      signal_state=host_count_;return;
    }}
    if (guest_count == host_count_) {{''')
edit('kernel/xmutant.cc','  assert_not_null(mutant_);',f'''  assert_not_null(mutant_);
  if ({E}) {S}.CreateObject(reinterpret_cast<uintptr_t>(this),
      emucap_xenia::Scheduler::ObjectKind::Mutant,initial_owner?0:1,1,
      initial_owner?XThread::GetCurrentThreadId():0);''')
edit('kernel/xmutant.cc','''X_STATUS XMutant::ReleaseMutant(uint32_t priority_increment, bool abandon,
                                bool wait) {''',f'''X_STATUS XMutant::ReleaseMutant(uint32_t priority_increment, bool abandon,
                                bool wait) {{
  if ({E}) {{
    set_priority_increment(priority_increment);
    return {S}.Release(reinterpret_cast<uintptr_t>(this),1)
        ? X_STATUS_SUCCESS : X_STATUS_MUTANT_NOT_OWNED;
  }}''')
# Timeout units are virtual microseconds. Absolute values use the canonical epoch.
edit('kernel/xobject.cc','X_STATUS XObject::Wait(uint32_t wait_reason,',f'''static uint64_t EmucapWaitDuration(uint64_t* timeout) {{
  if(!timeout)return emucap_xenia::Scheduler::Forever;
  int64_t value=static_cast<int64_t>(*timeout);
  uint64_t ns=value<0?uint64_t(0)-uint64_t(value):
      (*timeout>Clock::QueryGuestSystemTime()?*timeout-Clock::QueryGuestSystemTime():0);
  return ns/10+(ns%10!=0);
}}
static X_STATUS EmucapFinishWait(uint32_t status) {{
  if(status==emucap_xenia::Scheduler::UserApc){{
    auto thread=XThread::GetCurrentThread();
    {S}.ClearAlert(thread->thread_id());xboxkrnl::xeProcessUserApcs(thread->thread_state()->context());
  }}
  return status;
}}

X_STATUS XObject::Wait(uint32_t wait_reason,''')
edit('kernel/xobject.cc','static uint64_t EmucapWaitDuration(',f'''static bool EmucapModeledWait(XObject* object) {{
  if(!object)return false;
  switch(object->type()){{
    case XObject::Type::Event:case XObject::Type::Semaphore:
    case XObject::Type::Mutant:case XObject::Type::Timer:
    case XObject::Type::Thread:break;
    default:return false;
  }}
  return {S}.HasObject(reinterpret_cast<uintptr_t>(object));
}}
static uint64_t EmucapWaitDuration(''')
single_legacy=f'''  if ({E} && {S}.Owns() && {S}.HasObject(reinterpret_cast<uintptr_t>(this))) {{'''
single_guard=f'''  if ({E} && {S}.Owns()) {{
    if(!EmucapModeledWait(this))return X_STATUS_NOT_SUPPORTED;'''
migrate('kernel/xobject.cc',single_legacy,single_guard)
edit('kernel/xobject.cc','''                       uint32_t alertable, uint64_t* opt_timeout) {
  auto wait_handle = GetWaitHandle();''',f'''                       uint32_t alertable, uint64_t* opt_timeout) {{
{single_guard}
    uint32_t result={S}.Wait({{reinterpret_cast<uintptr_t>(this)}},false,
        EmucapWaitDuration(opt_timeout),alertable!=0);
    if(result==0 || result==0x80)WaitCallback();
    return EmucapFinishWait(result);
  }}
  auto wait_handle = GetWaitHandle();''')
multiple_legacy=f'''  if ({E} && {S}.Owns()) {{
    std::vector<uint64_t> keys;
    for(uint32_t i=0;i<count;++i){{
      auto key=reinterpret_cast<uintptr_t>(objects[i]);
      if(!{S}.HasObject(key)){{keys.clear();break;}}
      keys.push_back(key);
    }}
    if(keys.size()==count && count){{
      uint32_t status={S}.Wait(keys,wait_type==0,EmucapWaitDuration(opt_timeout),alertable!=0);
      if(status<count || (status>=0x80 && status<0x80+count)){{
        if(!wait_type)for(uint32_t i=0;i<count;++i)objects[i]->WaitCallback();
        else objects[status>=0x80?status-0x80:status]->WaitCallback();
      }}
      return EmucapFinishWait(status);
    }}
  }}'''
multiple_guard=f'''  if ({E} && {S}.Owns()) {{
    if(!count || count>64 || wait_type>1 || !objects)return X_STATUS_INVALID_PARAMETER;
    std::vector<uint64_t> keys;
    for(uint32_t i=0;i<count;++i){{
      if(!objects[i])return X_STATUS_INVALID_PARAMETER;
      auto key=reinterpret_cast<uintptr_t>(objects[i]);
      if(!EmucapModeledWait(objects[i]))return X_STATUS_NOT_SUPPORTED;
      keys.push_back(key);
    }}
    uint32_t status={S}.Wait(keys,wait_type==0,EmucapWaitDuration(opt_timeout),alertable!=0);
    if(status<count || (status>=0x80 && status<0x80+count)){{
      if(!wait_type)for(uint32_t i=0;i<count;++i)objects[i]->WaitCallback();
      else objects[status>=0x80?status-0x80:status]->WaitCallback();
    }}
    return EmucapFinishWait(status);
  }}'''
migrate('kernel/xobject.cc',multiple_legacy,multiple_guard)
edit('kernel/xobject.cc','  xe::threading::WaitHandle* wait_handles[64];',multiple_guard+'\n  xe::threading::WaitHandle* wait_handles[64];')
signal_legacy=f'''  if ({E} && {S}.Owns()) {{
    // No yield between signaling and enrolling the wait: the token makes this
    // a single guest transaction even when the native stacks are different.
    switch(signal_object->type()){{
      case Type::Event:static_cast<XEvent*>(signal_object)->Set(0,false);break;
      case Type::Semaphore:if(!static_cast<XSemaphore*>(signal_object)->ReleaseSemaphore(1,nullptr))return X_STATUS_INVALID_PARAMETER;break;
      case Type::Mutant:static_cast<XMutant*>(signal_object)->ReleaseMutant(0,false,false);break;
      default:return X_STATUS_INVALID_PARAMETER;
    }}
    return wait_object->Wait(wait_reason,processor_mode,alertable,opt_timeout);
  }}'''
signal_guard=f'''  if ({E} && {S}.Owns()) {{
    if(!signal_object || !wait_object)return X_STATUS_INVALID_PARAMETER;
    if(!{S}.HasObject(reinterpret_cast<uintptr_t>(signal_object)) ||
       !EmucapModeledWait(wait_object))return X_STATUS_NOT_SUPPORTED;
    // No yield between signaling and enrolling the wait: the token makes this
    // a single guest transaction even when the native stacks are different.
    switch(signal_object->type()){{
      case Type::Event:static_cast<XEvent*>(signal_object)->Set(0,false);break;
      case Type::Semaphore:if(!static_cast<XSemaphore*>(signal_object)->ReleaseSemaphore(1,nullptr))return X_STATUS_INVALID_PARAMETER;break;
      case Type::Mutant:{{
        auto status=static_cast<XMutant*>(signal_object)->ReleaseMutant(0,false,false);
        if(status!=X_STATUS_SUCCESS)return status;
        break;
      }}
      default:return X_STATUS_INVALID_PARAMETER;
    }}
    return wait_object->Wait(wait_reason,processor_mode,alertable,opt_timeout);
  }}'''
migrate('kernel/xobject.cc',signal_legacy,signal_guard)
edit('kernel/xobject.cc','''                                uint32_t alertable, uint64_t* opt_timeout) {
  auto timeout_ms =''',f'''                                uint32_t alertable, uint64_t* opt_timeout) {{
{signal_guard}
  auto timeout_ms =''')
# Reject invalid guest arrays before fixed native arrays or guest lookups.
edit('kernel/xboxkrnl/xboxkrnl_threading.cc',
     '    lpqword_t timeout_ptr, pointer_t<X_KWAIT_BLOCK> wait_block_array_ptr) {',
     f'''    lpqword_t timeout_ptr, pointer_t<X_KWAIT_BLOCK> wait_block_array_ptr) {{
  if ({E} && {S}.Owns() &&
      (!count || count>64 || wait_type>1 || !objects_ptr))return X_STATUS_INVALID_PARAMETER;''')
edit('kernel/xboxkrnl/xboxkrnl_threading.cc',
     '                                      uint64_t* timeout_ptr) {',
     f'''                                      uint64_t* timeout_ptr) {{
  if ({E} && {S}.Owns() &&
      (!count || count>64 || wait_type>1 || !handles))return X_STATUS_INVALID_PARAMETER;''')
# Completion ports have no modeled scheduler admission yet. Their boolean
# native API must not turn an unsupported guest call into a host timeout.
for path in ['kernel/xiocompletion.cc','kernel/xboxkrnl/xboxkrnl_io.cc']:include(path)
edit('kernel/xboxkrnl/xboxkrnl_io.cc',
     '    pointer_t<X_IO_STATUS_BLOCK> io_status_block, lpqword_t timeout) {',
     f'''    pointer_t<X_IO_STATUS_BLOCK> io_status_block, lpqword_t timeout) {{
  if ({E} && {S}.Owns())return X_STATUS_NOT_SUPPORTED;''')
edit('kernel/xiocompletion.cc',
     '                                        IONotification* notify) {',
     f'''                                        IONotification* notify) {{
  if ({E} && {S}.Owns())
    throw std::logic_error("unsupported deterministic completion-port wait");''')
# Guest callbacks must not retain the host global lock over a scheduler poll.
edit('kernel/xboxkrnl/xboxkrnl_threading.cc','  uint32_t routine = dpc->routine;',f'''  if ({E}) global_lock.unlock();
  uint32_t routine = dpc->routine;''')
print('dispatcher wait hooks: ok')

# Virtual timers signal dispatcher objects and enqueue (never execute) PPC APCs.
edit('kernel/xtimer.h','  std::mutex timer_lock_;','  std::mutex timer_lock_;\n  uint64_t emucap_event_ = 0;')
edit('kernel/xtimer.cc','XTimer::~XTimer() = default;',f'''XTimer::~XTimer() {{if ({E} && emucap_event_) {S}.Cancel(emucap_event_);}}''')
edit('kernel/xtimer.cc','  assert_not_null(timer_);',f'''  assert_not_null(timer_);
  if ({E}) {S}.CreateObject(reinterpret_cast<uintptr_t>(this),
      timer_type==0 ? emucap_xenia::Scheduler::ObjectKind::ManualEvent
                    : emucap_xenia::Scheduler::ObjectKind::AutoEvent,0);''')
# Migrate an already prepared timer hook without resetting the upstream cache.
p=Path('src/xenia/kernel/xtimer.cc');text=p.read_text()
legacy='''            target->EnqueueApc(routine,routine_arg,uint32_t(time),uint32_t(time>>32));
          }
        });'''
modeled='''            target->EnqueueApc(routine,routine_arg,uint32_t(time),uint32_t(time>>32));
          }
        }, {0x54494d4552000001ull,s.LogicalObjectId(key),target->thread_id(),routine,routine_arg});'''
if legacy in text:p.write_text(text.replace(legacy,modeled))
edit('kernel/xtimer.cc','''                          uint32_t routine, uint32_t routine_arg, bool resume) {
  using xe::chrono::WinSystemClock;''',f'''                          uint32_t routine, uint32_t routine_arg, bool resume) {{
  if ({E}) {{
    auto& s={S};if(emucap_event_)s.Cancel(emucap_event_);
    auto key=reinterpret_cast<uintptr_t>(this);s.Set(key,0);
    uint64_t interval=due_time<0?uint64_t(0)-uint64_t(due_time):
        (uint64_t(due_time)>Clock::QueryGuestSystemTime()?uint64_t(due_time)-Clock::QueryGuestSystemTime():0);
    callback_thread_=XThread::GetCurrentThread();
    auto target=retain_object(callback_thread_);
    emucap_event_=s.Schedule(s.Now()+interval/10+(interval%10!=0),uint64_t(period_ms)*1000,
        [this,key,target,routine,routine_arg]{{
          {S}.Set(key,1);
          if(routine){{
            uint64_t time=Clock::QueryGuestSystemTime();
            target->EnqueueApc(routine,routine_arg,uint32_t(time),uint32_t(time>>32));
          }}
        }}, {{0x54494d4552000001ull,s.LogicalObjectId(key),target->thread_id(),routine,routine_arg}});
    return resume?X_STATUS_TIMER_RESUME_IGNORED:X_STATUS_SUCCESS;
  }}
  using xe::chrono::WinSystemClock;''')
edit('kernel/xtimer.cc','X_STATUS XTimer::Cancel() {',f'''X_STATUS XTimer::Cancel() {{
  if ({E}) {{
    if(emucap_event_){S}.Cancel(emucap_event_);
    emucap_event_=0;return X_STATUS_SUCCESS;
  }}''')
# Avoid host APC arrival or native zero-duration sleeps deciding Delay results.
edit('kernel/xthread.cc','''  if (alertable && xe::threading::AlertableSleep(std::chrono::milliseconds(0)) ==
                       xe::threading::SleepResult::kAlerted) {
    return X_STATUS_USER_APC;
  }
''','  // Alertable result is selected by the virtual dispatcher above.\n')
print('virtual timer hooks: ok')
# Cache repair for the canonical-date fix already present in apply-det-hooks.py.
edit('emulator.cc','  Clock::set_guest_system_time_base(Clock::QueryHostSystemTime());',
     '  if (!Clock::emucap_deterministic()) {\n    Clock::set_guest_system_time_base(Clock::QueryHostSystemTime());\n  }')

# Native UI/control submissions share this queue with the CP. Drain each native
# function outside its mutex; a guest callback may park inside the function.
edit('gpu/command_processor.h','  std::queue<std::function<void()>> pending_fns_;','''  std::queue<std::function<void()>> pending_fns_;
  std::mutex pending_fns_mutex_;
  bool EmucapHasPendingCalls();
  void EmucapDrainPendingCalls();''')
edit('gpu/command_processor.cc','''  if (pending_fns_.empty() &&
      kernel::XThread::IsInThread(worker_thread_.get())) {
    fn();
  } else {
    pending_fns_.push(std::move(fn));
  }''','''  if (!EmucapHasPendingCalls() && kernel::XThread::IsInThread(worker_thread_.get())) {
    fn();
  } else {
    {std::lock_guard<std::mutex> lock(pending_fns_mutex_);pending_fns_.push(std::move(fn));}
    if (emucap_xenia::Scheduler::Enabled()) emucap_xenia::Scheduler::Global().Notify();
    write_ptr_index_event_->Set();
  }''')
edit('gpu/command_processor.cc','''    while (!pending_fns_.empty()) {
      auto fn = std::move(pending_fns_.front());
      pending_fns_.pop();
      fn();
    }''','    EmucapDrainPendingCalls();')
edit('gpu/command_processor.cc','''worker_running_ && pending_fns_.empty() &&''','''worker_running_ && !EmucapHasPendingCalls() &&''')
edit('gpu/command_processor.cc','''!worker_running_ || !pending_fns_.empty())''','''!worker_running_ || EmucapHasPendingCalls())''')
edit('gpu/command_processor.cc','void CommandProcessor::ClearCaches() {}','''bool CommandProcessor::EmucapHasPendingCalls() {
  std::lock_guard<std::mutex> lock(pending_fns_mutex_);return !pending_fns_.empty();
}
void CommandProcessor::EmucapDrainPendingCalls() {
  for(;;){
    std::function<void()> fn;
    {
      std::lock_guard<std::mutex> lock(pending_fns_mutex_);
      if(pending_fns_.empty())return;
      fn=std::move(pending_fns_.front());pending_fns_.pop();
    }
    fn();
  }
}
void CommandProcessor::ClearCaches() {}''')

# Canonical continuation state, excluding backend handles, native events and
# asynchronous completion readiness. Called only at the frozen token boundary.
edit('gpu/command_processor.h','  uint32_t counter() const { return counter_; }','''  uint32_t counter() const { return counter_; }
  std::vector<uint64_t> EmucapSemanticWords() const {
    return {counter_,primary_buffer_ptr_,primary_buffer_size_,read_ptr_index_,
      read_ptr_update_freq_,read_ptr_writeback_ptr_,write_ptr_index_.load(),
      emucap_det_read_,uint64_t(emucap_det_stalled_)};
  }''')
for path in ['kernel/xboxkrnl/xboxkrnl_crypt.cc','kernel/xam/xam_net.cc']:include(path)
edit('kernel/xboxkrnl/xboxkrnl_crypt.cc','void XeCryptRandom_entry(lpvoid_t buf, dword_t buf_size) {',f'''void XeCryptRandom_entry(lpvoid_t buf, dword_t buf_size) {{
  if ({E}) {{{S}.RandomBytes(buf,buf_size);return;}}''')
edit('kernel/xam/xam_net.cc','  std::random_device rnd;',f'''  if ({E}) {{
    {S}.RandomBytes(buffer_data_ptr,length);return X_ERROR_SUCCESS;
  }}
  std::random_device rnd;''')
edit('kernel/xam/xam_info.cc','dword_result_t RtlRandom_entry(lpdword_t seed_out) {','''const int32_t* EmucapRtlRandomState() { return XamRtlRandomTable; }

dword_result_t RtlRandom_entry(lpdword_t seed_out) {''')

# The actual recursive host mutex, including direct lock/try_lock users, gates
# token preemption until its outermost release. Fast native mutexes are unchanged.
include('base/mutex.cc')
edit('base/mutex.cc','namespace xe {','''namespace xe {
namespace {
struct EmucapHostAcquire {
  ~EmucapHostAcquire(){if(emucap_xenia::Scheduler::Enabled())
    emucap_xenia::Scheduler::Global().EnterHostCritical();}
};
struct EmucapHostRelease {
  ~EmucapHostRelease(){if(emucap_xenia::Scheduler::Enabled())
    emucap_xenia::Scheduler::Global().LeaveHostCritical();}
};
}''')
edit('base/mutex.cc','void xe_global_mutex::lock() {','void xe_global_mutex::lock() {\n  EmucapHostAcquire emucap_acquired;',2)
edit('base/mutex.cc','void xe_global_mutex::unlock() {','void xe_global_mutex::unlock() {\n  EmucapHostRelease emucap_released;',2)
# try_lock must increase nesting only when it succeeds.
p=Path('src/xenia/base/mutex.cc');text=p.read_text()
anchor='bool xe_global_mutex::try_lock() {';offset=0
while True:
    begin=text.find(anchor,offset)
    if begin<0:break
    pos=begin+len(anchor);depth=1
    while depth:
        if text[pos]=='{':depth+=1
        elif text[pos]=='}':depth-=1
        pos+=1
    body=text[begin:pos]
    if 'EnterHostCritical' not in body:
        body=body.replace('return true;','if(emucap_xenia::Scheduler::Enabled()) emucap_xenia::Scheduler::Global().EnterHostCritical();\n    return true;')
        text=text[:begin]+body+text[pos:]
    offset=begin+len(body)
if p.read_text()!=text:p.write_text(text)

# Compact exact-count shared poll and fail-closed native JIT/fault paths.
include('cpu/backend/x64/x64_backend.cc')
edit('cpu/backend/x64/x64_backend.h','  GuestToHostThunk guest_to_host_thunk() const { return guest_to_host_thunk_; }','  GuestToHostThunk guest_to_host_thunk() const { return guest_to_host_thunk_; }\n  void* emucap_poll_thunk() const { return emucap_poll_thunk_; }')
edit('cpu/backend/x64/x64_backend.h','  GuestToHostThunk guest_to_host_thunk_;','  GuestToHostThunk guest_to_host_thunk_;\n  void* emucap_poll_thunk_ = nullptr;')
edit('cpu/backend/x64/x64_backend.cc','  GuestToHostThunk EmitGuestToHostThunk();','  GuestToHostThunk EmitGuestToHostThunk();\n  void* EmitEmucapPollThunk();')
edit('cpu/backend/x64/x64_backend.cc','  guest_to_host_thunk_ = thunk_emitter.EmitGuestToHostThunk();','  guest_to_host_thunk_ = thunk_emitter.EmitGuestToHostThunk();\n  if (emucap_xenia::Scheduler::Enabled()) emucap_poll_thunk_ = thunk_emitter.EmitEmucapPollThunk();')
edit('cpu/backend/x64/x64_backend.cc','GuestToHostThunk X64HelperEmitter::EmitGuestToHostThunk() {','static uint64_t EmucapSchedulerPoll(void*) {\n  emucap_xenia::Scheduler::Global().Poll(1);\n  return 0;\n}\nvoid* X64HelperEmitter::EmitEmucapPollThunk() {\n  _code_offsets offsets = {};\n  offsets.prolog = getSize();\n  // The call site supplied one return address: 200 scratch + 16 saved bytes\n  // brings RSP back to native-call alignment. The unwind frame is 216 bytes.\n  pushfq(); push(rax); sub(rsp, 200);\n  offsets.prolog_stack_alloc = getSize();\n  offsets.body = getSize();\n  vmovups(ptr[rsp], xmm0); vstmxcsr(dword[rsp + 16]);\n  for (int reg=6; reg<16; ++reg)\n    vmovups(ptr[rsp + 32 + (reg-6)*16], Xbyak::Xmm(reg));\n  CallNative(EmucapSchedulerPoll);\n  for (int reg=6; reg<16; ++reg)\n    vmovups(Xbyak::Xmm(reg), ptr[rsp + 32 + (reg-6)*16]);\n  vldmxcsr(dword[rsp + 16]); vmovups(xmm0, ptr[rsp]);\n  offsets.epilog = getSize();\n  add(rsp, 200); pop(rax); popfq(); ret();\n  offsets.tail = getSize();\n  return EmitCurrentForOffsets(offsets, 216);\n}\n\nGuestToHostThunk X64HelperEmitter::EmitGuestToHostThunk() {')
edit('cpu/backend/code_cache_base.h','\n    using namespace xe::literals;\n    uint8_t* code_execute_address;\n    {\n      auto global_lock = global_critical_region_.Acquire();\n\n      code_execute_address =\n          generated_code_execute_base_ + generated_code_offset_;\n      code_execute_address_out = code_execute_address;\n      uint8_t* code_write_address =\n          generated_code_write_base_ + generated_code_offset_;\n      code_write_address_out = code_write_address;\n      generated_code_offset_ += xe::round_up(func_info.code_size.total, 16);\n\n      auto tail_write_address =\n          generated_code_write_base_ + generated_code_offset_;\n\n      auto unwind_reservation = self().RequestUnwindReservation(\n          generated_code_write_base_ + generated_code_offset_);\n      generated_code_offset_ += xe::round_up(unwind_reservation.data_size, 16);\n\n      auto end_write_address =\n          generated_code_write_base_ + generated_code_offset_;\n\n      size_t high_mark = generated_code_offset_;\n\n      generated_code_map_.emplace_back(\n          (uint64_t(code_execute_address - generated_code_execute_base_)\n           << 32) |\n              generated_code_offset_,\n          function_info);\n\n      // Commit memory if needed.\n      EnsureCommitted(high_mark);\n\n      // Copy code.\n      std::memcpy(code_write_address, machine_code, func_info.code_size.total);\n\n      // Fill unused tail/unwind gap with arch-specific trap instructions.\n      self().FillCode(\n          tail_write_address,\n          static_cast<size_t>(end_write_address - tail_write_address));\n\n      // Flush I-cache for code and fill regions.\n      self().FlushCodeRange(code_write_address, func_info.code_size.total);\n      if (tail_write_address < end_write_address) {\n        self().FlushCodeRange(\n            tail_write_address,\n            static_cast<size_t>(end_write_address - tail_write_address));\n      }\n\n      // Platform-specific unwind registration.\n      self().PlaceCode(guest_address, machine_code, func_info,\n                       code_execute_address, unwind_reservation);\n    }\n\n    // Post-placement hook (e.g. VTune notification).\n    self().OnCodePlaced(guest_address, function_info, code_execute_address,\n                        func_info.code_size.total);\n\n    // Fix up indirection table.\n    if (guest_address && indirection_table_base_) {\n      uint32_t* indirection_slot = reinterpret_cast<uint32_t*>(\n          indirection_table_base_ + (guest_address - kIndirectionTableBase));\n      *indirection_slot =\n          uint32_t(reinterpret_cast<uint64_t>(code_execute_address));\n    }\n  ','\n    uint8_t* code_execute_address;\n    {\n      auto global_lock = global_critical_region_.Acquire();\n      const size_t initial=generated_code_offset_;\n      const size_t code_end=emucap_xenia::CodeCacheReserveEnd(initial,func_info.code_size.total,kGeneratedCodeSize);\n      auto unwind_reservation=self().RequestUnwindReservation(generated_code_write_base_+code_end);\n      const size_t end=emucap_xenia::CodeCacheReserveEnd(code_end,unwind_reservation.data_size,kGeneratedCodeSize);\n      // Check both reservations and all commits before publishing offsets,\n      // map entries, output addresses or copying a single byte.\n      EnsureCommitted(end);\n      code_execute_address=generated_code_execute_base_+initial;\n      uint8_t* code_write_address=generated_code_write_base_+initial;\n      uint8_t* tail_write_address=generated_code_write_base_+code_end;\n      uint8_t* end_write_address=generated_code_write_base_+end;\n      std::memcpy(code_write_address,machine_code,func_info.code_size.total);\n      self().FillCode(tail_write_address,static_cast<size_t>(end_write_address-tail_write_address));\n      self().FlushCodeRange(code_write_address,func_info.code_size.total);\n      if(tail_write_address<end_write_address)self().FlushCodeRange(tail_write_address,static_cast<size_t>(end_write_address-tail_write_address));\n      self().PlaceCode(guest_address,machine_code,func_info,code_execute_address,unwind_reservation);\n      generated_code_map_.emplace_back((uint64_t(initial)<<32)|end,function_info);\n      generated_code_offset_=end;\n      code_execute_address_out=code_execute_address;\n      code_write_address_out=code_write_address;\n    }\n    self().OnCodePlaced(guest_address,function_info,code_execute_address,func_info.code_size.total);\n    if(guest_address && indirection_table_base_){\n      auto* slot=reinterpret_cast<uint32_t*>(indirection_table_base_+(guest_address-kIndirectionTableBase));\n      *slot=uint32_t(reinterpret_cast<uint64_t>(code_execute_address));\n    }\n  ')
edit('cpu/backend/code_cache_base.h','\n    size_t high_mark;\n    uint8_t* data_address = nullptr;\n    {\n      auto global_lock = global_critical_region_.Acquire();\n      data_address = generated_code_write_base_ + generated_code_offset_;\n      generated_code_offset_ += xe::round_up(length, 16);\n      high_mark = generated_code_offset_;\n    }\n    EnsureCommitted(high_mark);\n    std::memcpy(data_address, data, length);\n    return uint32_t(uintptr_t(data_address));\n  ','\n    auto global_lock=global_critical_region_.Acquire();\n    const size_t end=emucap_xenia::CodeCacheReserveEnd(generated_code_offset_,length,kGeneratedCodeSize);\n    EnsureCommitted(end);\n    uint8_t* address=generated_code_write_base_+generated_code_offset_;\n    std::memcpy(address,data,length);\n    generated_code_offset_=end;\n    return uint32_t(uintptr_t(address));\n  ')
edit('cpu/backend/code_cache_base.h','\n    using namespace xe::literals;\n    size_t old_commit_mark, new_commit_mark;\n    do {\n      old_commit_mark = generated_code_commit_mark_;\n      if (high_mark <= old_commit_mark) {\n        break;\n      }\n      new_commit_mark = old_commit_mark + 16_MiB;\n      if (generated_code_execute_base_ == generated_code_write_base_) {\n        xe::memory::AllocFixed(generated_code_execute_base_, new_commit_mark,\n                               xe::memory::AllocationType::kCommit,\n                               xe::memory::PageAccess::kExecuteReadWrite);\n      } else {\n        xe::memory::AllocFixed(generated_code_execute_base_, new_commit_mark,\n                               xe::memory::AllocationType::kCommit,\n                               xe::memory::PageAccess::kExecuteReadOnly);\n        xe::memory::AllocFixed(generated_code_write_base_, new_commit_mark,\n                               xe::memory::AllocationType::kCommit,\n                               xe::memory::PageAccess::kReadWrite);\n      }\n    } while (generated_code_commit_mark_.compare_exchange_weak(\n        old_commit_mark, new_commit_mark));\n  ','\n    // All callers hold the global region, including data placement. Publish\n    // the committed high-water mark only after every native mapping succeeds.\n    size_t end=emucap_xenia::CodeCacheCommitEnd(high_mark,generated_code_commit_mark_.load(),kGeneratedCodeSize,[&](size_t bytes){\n      if(generated_code_execute_base_==generated_code_write_base_)\n        return xe::memory::AllocFixed(generated_code_execute_base_,bytes,xe::memory::AllocationType::kCommit,xe::memory::PageAccess::kExecuteReadWrite)!=nullptr;\n      if(!xe::memory::AllocFixed(generated_code_execute_base_,bytes,xe::memory::AllocationType::kCommit,xe::memory::PageAccess::kExecuteReadOnly))return false;\n      return xe::memory::AllocFixed(generated_code_write_base_,bytes,xe::memory::AllocationType::kCommit,xe::memory::PageAccess::kReadWrite)!=nullptr;\n    });\n    generated_code_commit_mark_.store(end);\n  ')
edit('cpu/backend/code_cache_base.h','#include "xenia/base/mutex.h"','#include "xenia/base/mutex.h"\n#include "xenia/app/emucap/emucap_xenia_code_cache.h"')
edit('base/exception_handler_posix.cc','#include <signal.h>','#include <signal.h>\n#include <unistd.h>')
edit('base/exception_handler_posix.cc','static void ExceptionHandlerCallback(int signal_number','static void EmucapUnhandledNativeSignal(int signal_number) {\n  // No emulator handler accepted this synchronous native fault. Never return\n  // to the unchanged faulting instruction (which otherwise retries forever).\n  struct sigaction action{};\n  action.sa_handler=SIG_DFL;\n  sigemptyset(&action.sa_mask);\n  sigaction(signal_number,&action,nullptr);\n  sigset_t unblock;\n  sigemptyset(&unblock);sigaddset(&unblock,signal_number);\n  sigprocmask(SIG_UNBLOCK,&unblock,nullptr);\n  raise(signal_number);\n  _exit(128+signal_number);\n}\n\nstatic void ExceptionHandlerCallback(int signal_number')
edit('base/exception_handler_posix.cc','      return;\n    }\n  }\n}\n\nvoid ExceptionHandler::Install','      return;\n    }\n  }\n  EmucapUnhandledNativeSignal(signal_number);\n}\n\nvoid ExceptionHandler::Install')

# Native setup completes at defined parks before the first guest actor is
# registered. Keep real queue tickets/wait sequences; never renumber digest state.
edit('gpu/command_processor.h','  virtual ~CommandProcessor();','  virtual ~CommandProcessor();\n  void EmucapBootstrapBarrier();')
edit('gpu/command_processor.cc','  worker_thread_->Create();','  worker_thread_->Create();\n  if (emucap_xenia::Scheduler::Enabled()) EmucapBootstrapBarrier();')
edit('gpu/command_processor.cc','void CommandProcessor::Shutdown() {',f'''void CommandProcessor::EmucapBootstrapBarrier() {{
  {S}.WaitForPark(worker_thread_->thread_id(),[this] {{return !EmucapHasPendingCalls();}});
}}

void CommandProcessor::Shutdown() {{''')
edit('emulator.cc','  auto main_thread = kernel_state_->LaunchModule(module);','''  if (Clock::emucap_deterministic() && graphics_system_) {
    graphics_system_->command_processor()->EmucapBootstrapBarrier();
  }
  auto main_thread = kernel_state_->LaunchModule(module);''')
