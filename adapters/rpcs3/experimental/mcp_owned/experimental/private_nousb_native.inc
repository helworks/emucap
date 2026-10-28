// EMUCAP_PRIVATE_NOUSB:actual-native-endpoints-v1
// Appended in the actual hidden type's TU. No Native fields/layout are changed.
#include "emucap_rpcs3_observation_guard.h"
#include "emucap_rpcs3_spu_compiler_idle.h"
#include "emucap_rpcs3_debug_workers_idle.h"
#include "private_thread_writer_fence.h"
#include "Emu/RSX/RSXThread.h"
namespace emucap_rpcs3::private_nousb {
struct NativeAccessV1 {
  static void lock_transfers(ClassLeaseV1::Impl&);
  static bool inherited_collection(const named_thread<usb_handler_thread>& thread,WordsV1& words,std::string& error) {
    const auto native=debug_workers_idle::NativeAccess::state(thread);
    words.insert(words.end(),{{"worker.state",native.state},{"worker.os_born",native.os_born},
      {"worker.tasks_present",native.tasks},{"worker.control_pending",native.control_pending}});
    if(native.state!=static_cast<u32>(thread_state::finished)||!native.os_born||native.tasks||native.control_pending) {
      error="NoUSB actual inherited lifecycle/tasks/control unsupported";return false;
    }
    return true;
  }
  static bool snapshot(const usb_handler_thread& usb,WordsV1& output,std::string& error) {
    WordsV1 result;
    auto word=[&](const char* name,std::uint64_t value){result.emplace_back(name,value);};
    word("handled_devices",usb.handled_devices.size());word("pad_to_usb",usb.pad_to_usb.size());
    word("is_init",+usb.is_init);word("ppu_waiter_present",usb.sq!=nullptr);
    word("hotplug_timeout",+usb.usb_hotplug_timeout);word("hotplug_supported",+usb.hotplug_supported);
    word("device_counter",+usb.dev_counter);word("transfer_counter",usb.transfer_counter);
    word("pipe_counter",usb.pipe_counter);word("ldds",usb.ldds.size());word("open_pipes",usb.open_pipes.size());
    word("fake_transfers",usb.fake_transfers.size());word("queued_events",usb.usbd_events.size());
    word("usb_devices",usb.usb_devices.size());word("passthrough_devices",usb.usb_passthrough_devices.size());
    word("libusb_context_present",usb.ctx!=nullptr);
#if SYS_USBD_HOTPLUG_SUPPORTED
    word("hotplug_callback_handle",usb.callback_handle);
#endif
    const bool initial=usb.handled_devices.empty()&&usb.pad_to_usb.empty()&&!usb.is_init&&usb.sq==nullptr&&
      +usb.usb_hotplug_timeout==umax&&!usb.hotplug_supported&&+usb.dev_counter==1&&usb.transfer_counter==0&&
      usb.pipe_counter==0x10&&usb.ldds.empty()&&usb.open_pipes.empty()&&usb.fake_transfers.empty()&&
      usb.usbd_events.empty()&&usb.usb_devices.empty()&&usb.usb_passthrough_devices.empty()&&!usb.ctx
#if SYS_USBD_HOTPLUG_SUPPORTED
      &&usb.callback_handle==0
#endif
      ;
    if(!initial){error="NoUSB actual native resources/counters/queues are not pristine";return false;}
    for(std::size_t i=0;i<usb.location.size();++i) {
      result.emplace_back("location."+std::to_string(i),usb.location[i]);
      if(usb.location[i]){error="NoUSB actual native location changed";return false;}
    }
    for(std::size_t i=0;i<usb.transfers.size();++i) {
      const auto& transfer=usb.transfers[i];const auto prefix="transfer."+std::to_string(i)+".";
      auto field=[&](const char* name,std::uint64_t value){result.emplace_back(prefix+name,value);};
      field("assigned_number",transfer.assigned_number);field("transfer_id",transfer.transfer_id);
      field("result",static_cast<u32>(transfer.result));field("count",transfer.count);
      field("iso_buffer",transfer.iso_request.buf.addr());field("iso_start",transfer.iso_request.start_frame);
      field("iso_count",transfer.iso_request.num_packets);field("setup_bytes",transfer.setup_buf.size());
      field("libusb_transfer_present",transfer.transfer!=nullptr);field("busy",transfer.busy);
      field("control_destination_present",transfer.control_destbuf!=nullptr);field("fake",transfer.fake);
      field("expected_time",transfer.expected_time);field("expected_result",static_cast<u32>(transfer.expected_result));
      field("expected_count",transfer.expected_count);
      if(transfer.assigned_number||transfer.transfer_id||transfer.result||transfer.count||transfer.iso_request.buf||
         transfer.iso_request.start_frame||transfer.iso_request.num_packets||!transfer.setup_buf.empty()||
         transfer.transfer||transfer.busy||transfer.control_destbuf||transfer.fake||transfer.expected_time||
         transfer.expected_result||transfer.expected_count) {
        error="NoUSB actual native transfer state changed";return false;
      }
      for(std::size_t packet=0;packet<std::size(transfer.iso_request.packets);++packet) {
        result.emplace_back(prefix+"packet."+std::to_string(packet),transfer.iso_request.packets[packet]);
        if(transfer.iso_request.packets[packet]){error="NoUSB actual isochronous packet changed";return false;}
      }
    }
    output=std::move(result);error.clear();return true;
  }
};
namespace detail {
bool inherited_v1(const named_thread<usb_handler_thread>& named,WordsV1& words,std::string& error){
  const auto actual=debug_workers_idle::NativeAccess::state(named);
  if(actual.state!=static_cast<u32>(thread_state::finished)||!actual.os_born||actual.tasks||actual.control_pending){
    error="NoUSB inherited worker state/tasks/control are not pristine after writer seal";return false;
  }
  words.emplace_back("worker.state",actual.state);words.emplace_back("worker.os_born",actual.os_born);
  words.emplace_back("worker.tasks_present",actual.tasks);words.emplace_back("worker.control_pending",actual.control_pending);
  return true;
}
bool pristine_v1(const void* object,WordsV1& words,std::string& error) {
  if(!object){error="NoUSB native object missing";return false;}
  return NativeAccessV1::snapshot(*static_cast<const usb_handler_thread*>(object),words,error);
}
void construct_and_join_v1(const BindingV1& expected) {
  std::string error;
  if(+stx::g_launch_retainer||g_fxo->is_init<named_thread<usb_handler_thread>>())
    reject_v1("NoUSB actual USB object already born or worker globally retained");
  auto* actual=g_fxo->init<named_thread<usb_handler_thread>>();
  if(!actual)reject_v1("NoUSB actual FXO USB constructor failed");
  // Crucially use CONST named_thread join; no thread state()/opaque task drain.
  std::as_const(*actual)();
  if(static_cast<thread_state>(*actual)!=thread_state::finished||+stx::g_launch_retainer)
    reject_v1("NoUSB actual worker did not finish before global launch retainer");
  BindingV1 current;WordsV1 words;
  const auto* object=static_cast<const usb_handler_thread*>(actual);
  if(!current_binding_v1(current,error)||current!=expected||!pristine_v1(object,words,error)||
     !birth_state_v1().joined(current,object,error))
    reject_v1(error.empty()?"NoUSB post-join identity/configuration mismatch":error.c_str());
  const private_thread_writer_fence::Registry::Token* writer_token=nullptr;
  const void* base=&spu_compiler_idle::NativeAccess::base(*actual);
  if(!private_thread_writer_fence::actual_registry().seal(private_thread_writer_fence::Family::nousb,
       base,object,current.fxo,current.epoch,writer_token,error)||!inherited_v1(*actual,words,error))
    reject_v1(error.empty()?"NoUSB inherited writers are not excluded":error.c_str());
}
}
struct ClassLeaseV1::Impl {
  using Boundary=observation_guard::Guard<&::rsx::get_current_renderer>;
  const native_root::NativeIdentityCut& cut;
  observe::IdentityOrigin origin;
  std::function<bool()> verifier;
  named_thread<usb_handler_thread>& thread;
  BindingV1 binding;
  const private_thread_writer_fence::Registry::Token* writer_token=nullptr;
  std::unique_ptr<Boundary> boundary;
  std::thread::id owner=std::this_thread::get_id();
  std::unique_lock<shared_mutex> mutex,queue,transfers;
  bool revoked=false;
  Impl(const native_root::NativeIdentityCut& c,const observe::IdentityOrigin& o,std::function<bool()> v,
       named_thread<usb_handler_thread>& t,BindingV1 b,std::unique_ptr<Boundary> actual_boundary)
    :cut(c),origin(o),verifier(std::move(v)),thread(t),binding(std::move(b)),boundary(std::move(actual_boundary)),
     mutex(t.mutex,std::try_to_lock),queue(t.mutex_sq,std::try_to_lock) {
    // Private transfer mutex is exposed only by the zero-layout Native friend.
  }
  ~Impl(){if(owner!=std::this_thread::get_id())std::terminate();}
  bool bind_writer(std::string& error){
    return private_thread_writer_fence::actual_registry().find(private_thread_writer_fence::Family::nousb,
      &spu_compiler_idle::NativeAccess::base(thread),static_cast<const usb_handler_thread*>(&thread),
      binding.fxo,binding.epoch,writer_token,error);
  }
  bool actual(std::string& error) {
    if(owner!=std::this_thread::get_id()){error="NoUSB lease belongs to another thread";return false;}
    if(revoked||!cut.actual(origin,error)||!boundary->actual(error)||!cut.actual(origin,error))return false;
    if(!private_thread_writer_fence::actual_registry().bound(writer_token,private_thread_writer_fence::Family::nousb,
       &spu_compiler_idle::NativeAccess::base(thread),static_cast<const usb_handler_thread*>(&thread),
       binding.fxo,binding.epoch,error)){revoked=true;return false;}
    BindingV1 current;
    if(!detail::current_binding_v1(current,error)||current!=binding||
       !g_fxo->is_init<named_thread<usb_handler_thread>>()||
       &g_fxo->get<named_thread<usb_handler_thread>>()!=&thread||
       static_cast<thread_state>(thread)!=thread_state::finished||
       !detail::birth_state_v1().current(current,static_cast<usb_handler_thread*>(&thread),error)) {
      revoked=true;if(error.empty())error="NoUSB actual identity/profile/worker lifetime revoked";return false;
    }
    return cut.actual(origin,error);
  }
};
void NativeAccessV1::lock_transfers(ClassLeaseV1::Impl& held) {
  held.transfers=std::unique_lock<shared_mutex>(held.thread.mutex_transfers,std::try_to_lock);
}
ClassLeaseV1::ClassLeaseV1()=default;
ClassLeaseV1::~ClassLeaseV1()=default;
bool ClassLeaseV1::check(std::string& error) {
  if(!impl_){error="NoUSB class lease missing";return false;}
  auto& held=*impl_;
  if(!held.actual(error))return false;
  bool accepted=false;
#if defined(__cpp_exceptions)
  try {
#endif
    accepted=held.verifier&&held.verifier();
#if defined(__cpp_exceptions)
  }catch(...){(void)held.actual(error);held.revoked=true;error="NoUSB retained callback threw";return false;}
#endif
  const bool current=held.actual(error); // also AFTER FINAL true callbacks
  if(!accepted||!current){held.revoked=true;if(error.empty())error="NoUSB retained lease rejected";return false;}
  if(!held.mutex.owns_lock()||!held.queue.owns_lock()||!held.transfers.owns_lock()) {
    held.revoked=true;error="NoUSB native mutex is busy; no blocking under IDM";return false;
  }
  error.clear();return true;
}
bool ClassLeaseV1::collection_hotplug_v1() {
#if SYS_USBD_HOTPLUG_SUPPORTED
  return true;
#else
  return false;
#endif
}
bool ClassLeaseV1::actual_collection_v1(std::string& error) {
  if(!impl_){error="NoUSB collecting class lease missing";return false;}
  auto& h=*impl_;
  if(!h.actual(error))return false;
  if(!h.mutex.owns_lock()||!h.queue.owns_lock()||!h.transfers.owns_lock())return false;
  WordsV1 words;
  return NativeAccessV1::snapshot(h.thread,words,error)&&NativeAccessV1::inherited_collection(h.thread,words,error)&&h.actual(error);
}
bool ClassLeaseV1::snapshot_collection_v1(ReceiptV1& output,std::string& error) {
  return snapshot(output,error); // parent's snapshot includes the four inherited words once
}
bool ClassLeaseV1::snapshot(ReceiptV1& output,std::string& error) {
  if(!check(error))return false;
  ReceiptV1 result;
  if(!NativeAccessV1::snapshot(impl_->thread,result.words,error)||
     !detail::inherited_v1(impl_->thread,result.words,error)||!check(error))return false;
  result.birth_epoch=impl_->binding.epoch;result.generation=impl_->origin.generation;result.serial=impl_->origin.serial;
  result.resources_not_started=true;result.worker_finished=true;result.joined=true;
  output=std::move(result);error.clear();return true;
}
bool try_hold_v1(const native_root::NativeIdentityCut& cut,const observe::IdentityOrigin& origin,
    const std::function<bool()>& verifier,ClassLeaseV1& output,std::string& error) {
  if(output.impl_){error="NoUSB class lease already engaged";return false;}
  if(!guest_unavailable_v1()||!cut.actual(origin,error))return false;
  auto boundary=std::make_unique<ClassLeaseV1::Impl::Boundary>(origin.generation,verifier);
  if(!boundary->check(error)||!cut.actual(origin,error))return false;
  BindingV1 binding;
  if(!detail::current_binding_v1(binding,error)||!g_fxo->is_init<named_thread<usb_handler_thread>>()) {
    if(error.empty())error="NoUSB actual USB object absent";return false;
  }
  auto& actual=g_fxo->get<named_thread<usb_handler_thread>>();
  if(!detail::birth_state_v1().current(binding,static_cast<usb_handler_thread*>(&actual),error))return false;
  ClassLeaseV1 candidate;
  candidate.impl_=std::make_unique<ClassLeaseV1::Impl>(cut,origin,verifier,actual,binding,std::move(boundary));
  // This method is a Native friend so it may retain the real private mutex.
  NativeAccessV1::lock_transfers(*candidate.impl_);
  if(!candidate.impl_->bind_writer(error))return false;
  if(!candidate.check(error))return false;
  output.impl_=std::move(candidate.impl_);error.clear();return true;
}
} // namespace emucap_rpcs3::private_nousb
