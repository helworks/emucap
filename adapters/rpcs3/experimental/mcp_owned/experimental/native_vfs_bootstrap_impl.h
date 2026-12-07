// Private out-of-line implementation included only by the EH Native VFS TU.
// No new lock/Reader crosses Native cmd_list/HLE/entry bodies.
#pragma once
#include "../host/emucap_rpcs3_replay_identity.h"
#include "Emu/Cell/PPUModule.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include <array>
#include <atomic>
#include <bit>
#include <optional>
#include <vector>
extern void sys_initialize_tls(ppu_thread&,u64,u32,u32,u32);
// Strong retained ELF data binds the advertised ABI to the real linked module.
extern "C" {
[[gnu::used,gnu::retain,gnu::visibility("default")]]
extern const char emucap_rpcs3_vfs_bootstrap_abi_v1[] =
 "EMUCAP_RPCS3_VFS_BOOTSTRAP_ABI:native-loader-main-hle-queue21-v1";
}
namespace emucap_rpcs3::native_vfs {
namespace {
namespace bi=emucap_rpcs3_replay::identity;
enum class BootStage {preflight,published,tls_active,tls_done,guest,returned,failed};
struct BootPlan {
 const std::thread::id creator=std::this_thread::get_id();
 std::string content;bi::Identity artifacts;bi::Digest semantic{},base{};
 uint32_t elf_opd=0,code=0,toc=0,id=0,tls_address=0,tls_file=0,tls_memory=0,tls_function=0,malloc_page=0;
 uint64_t epoch=0;ppu_thread* target=nullptr;std::array<uint64_t,8> args{};
 std::array<uint64_t,21> words{};
 BootStage stage=BootStage::preflight;size_t next_head=0;
 bool lwmutex=false,born=false,producer=false,reserved=false,base_bound=false,hle_permit=false,entry_permit=false;
};
std::mutex boot_gate;
std::shared_ptr<BootPlan> boot_plan;
std::atomic<bool> boot_cancelled{false};
thread_local const BootPlan* boot_publisher=nullptr;
std::unique_lock<std::mutex> boot_lock() {
 std::unique_lock<std::mutex> lock(boot_gate,std::try_to_lock);
 if(!lock.owns_lock())reject("bootstrap metadata busy; never wait under Native locks");
 if(boot_cancelled.load(std::memory_order_acquire))reject("bootstrap revoked");
 return lock;
}
std::shared_ptr<BootPlan> boot_get(bool require_birth=true) {
 auto lock=boot_lock();
 if(!boot_plan||boot_plan->stage==BootStage::failed||(require_birth&&!boot_plan->born)){boot_cancelled.store(true,std::memory_order_release);reject("bootstrap birth unavailable");}
 return boot_plan;
}
void boot_fail(const std::shared_ptr<BootPlan>& plan) noexcept {
 boot_cancelled.store(true,std::memory_order_release);
 try {std::unique_lock lock(boot_gate,std::try_to_lock);if(lock.owns_lock()&&plan)plan->stage=BootStage::failed;}catch(...){}
}
void boot_policy() {
 const auto& libraries=g_cfg.core.libraries_control.get_set();
 if(!libraries.count("liblv2.sprx:hle")||!libraries.count("libsysmodule.sprx:hle")||
    libraries.count("liblv2.sprx:lle")||libraries.count("libsysmodule.sprx:lle")||
    Emu.IsVsh()||Emu.DeserialManager()||g_cfg.core.ppu_decoder!=ppu_decoder_type::_static)
  reject("bootstrap requires actual closed HLE loader/config; LLE/PRX admission absent");
}
bi::Identity boot_capture(const std::string& content) {
 boot_policy();bi::Identity current;std::string error;
 if(content.empty()||!bi::capture_runtime(content,current,error)||!bi::valid(current,error))reject(error.empty()?"bootstrap artifact identity absent":error);
 return current;
}
void boot_identity(const BootPlan& plan) {
 const auto actual=boot_capture(plan.content);std::string error;
 if(!bi::equal(plan.artifacts,actual,error)||plan.lwmutex!=bool(g_cfg.core.hle_lwmutex))reject(error.empty()?"bootstrap semantic configuration changed":error);
}
uint64_t boot_epoch(ppu_thread& ppu,bool consumer) {
 native_fxo_lifetime::Reader fxo;std::string error;
 if(!native_fxo_lifetime::try_read(fxo,error))reject(error);
 std::shared_lock<::shared_mutex> ids(id_manager::g_mutex,std::try_to_lock);
 if(!ids.owns_lock())reject("bootstrap actual IDM busy");
 const auto* actual=idm::check_unlocked<named_thread<ppu_thread>>(ppu.id);
 if(!actual||static_cast<const ppu_thread*>(actual)!=&ppu||!fxo.valid())reject("bootstrap PPU birth/lifetime mismatch");
 size_t ppus=0,spus=0,prxs=0;
 idm::select<named_thread<ppu_thread>>([&](u32,ppu_thread&){++ppus;},idm::unlocked);
 if(g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>())
  idm::select<named_thread<spu_thread>>([&](u32,spu_thread&){++spus;},idm::unlocked);
 if(g_fxo->is_init<id_manager::id_map<lv2_obj>>())
  idm::select<lv2_obj,lv2_prx>([&](u32,lv2_prx&){++prxs;},idm::unlocked);
 if(ppus!=1||spus||prxs||ppu.is_interrupt_thread)reject("bootstrap closure has foreign CPU/PRX resources");
 if(consumer) {
  if(cpu_thread::get_current<cpu_thread>()!=static_cast<cpu_thread*>(&ppu)||!native_scheduler::physical_owner(ppu.id))reject("bootstrap consumer is not actual Main Core owner");
 }else if(cpu_thread::get_current<cpu_thread>())reject("bootstrap creator is Guest-derived");
 return fxo.epoch();
}
void boot_source(const BootPlan& plan,ppu_thread& ppu,bool consumer) {
 if(plan.target!=&ppu||plan.id!=ppu.id||plan.epoch!=boot_epoch(ppu,consumer))reject("bootstrap source birth changed");
}
uint64_t boot_word(ppu_cmd cmd,uint32_t arg){return std::bit_cast<uint64_t>(cmd64{cmd,arg});}
void boot_recipe(BootPlan& p) {
 p.words={boot_word(ppu_cmd::initialize,0),boot_word(ppu_cmd::set_args,4),p.id,p.tls_address,p.tls_file,p.tls_memory,
  boot_word(ppu_cmd::hle_call,p.tls_function),boot_word(ppu_cmd::set_args,8),
  p.args[0],p.args[1],p.args[2],p.args[3],p.args[4],p.args[5],p.args[6],p.args[7],
  boot_word(ppu_cmd::set_gpr,11),p.elf_opd,boot_word(ppu_cmd::set_gpr,12),p.malloc_page,boot_word(ppu_cmd::entry_call,0)};
 bi::Hash hash;bi::field(hash,"Native-VFS-HLE-main-queue21-v1");
 bi::field(hash,emucap_rpcs3_vfs_bootstrap_abi_v1); // Effective compatibility policy, no optional env.
 // Logical Guest addresses/counts only. Host pointers, function indices, ID/epoch are physical checks.
 for(uint64_t value:std::array<uint64_t,10>{p.elf_opd,p.code,p.toc,p.tls_address,p.tls_file,p.tls_memory,p.malloc_page,p.args[0],p.args[3],uint64_t(p.lwmutex)})
  bi::field(hash,std::to_string(value));
 p.semantic=hash.Finish();
}
std::shared_ptr<v::Base> boot_actual_base(const BootPlan& p) {
 std::shared_ptr<v::Base> actual;
 {
  std::unique_lock lock(runtime().mutex,std::try_to_lock);
  if(!lock.owns_lock()||!runtime().initialized||runtime().closed||!runtime().base||!runtime().session)
   reject("bootstrap lacks actual published Native Session/Base lifetime");
  actual=runtime().base;
 }
 std::string error;
 if(!actual->validate(error)||actual->identity()!=p.base)reject(error.empty()?"bootstrap physical immutable Base differs":error);
 return actual; // Retains the actual sealed-FD owner, no metadata lock.
}
struct PublishOwner {
 const BootPlan* plan;
 explicit PublishOwner(const BootPlan* p):plan(p){if(boot_publisher)reject("nested bootstrap publisher");boot_publisher=p;}
 ~PublishOwner(){if(boot_publisher!=plan)std::terminate();boot_publisher=nullptr;}
};
}
void bootstrap_cancel_v1() noexcept {boot_cancelled.store(true,std::memory_order_release);}
void bootstrap_loader_preflight_v1(const std::string& content,uint32_t elf_opd,bool archive,bool virtual_load) {
 if(!requested())return;
 auto prepared=std::make_shared<BootPlan>();
 try {
  {auto lock=boot_lock();if(boot_plan)reject("bootstrap loader cannot rearm");boot_plan=prepared;}
  if(archive||virtual_load||!elf_opd||cpu_thread::get_current<cpu_thread>())reject("bootstrap is not original Native ELF loader");
  prepared->content=content;prepared->elf_opd=elf_opd;prepared->lwmutex=bool(g_cfg.core.hle_lwmutex);
  prepared->artifacts=boot_capture(content);
 }catch(...){boot_fail(prepared);throw;}
}
void bootstrap_publish_v1(ppu_thread& ppu,const std::string& content,uint32_t elf_opd,uint32_t selected_entry,
 size_t loaded_starts,uint32_t tls_address,uint32_t tls_file,uint32_t tls_memory,uint32_t tls_function,
 const std::array<uint64_t,8>& args,uint32_t malloc_page,NativeCallV1 native_publish) {
 auto p=boot_get(false);
 try {
  if(!native_publish||p->creator!=std::this_thread::get_id()||elf_opd!=p->elf_opd||
     selected_entry!=elf_opd||loaded_starts||tls_file>tls_memory||tls_memory>65536||
     tls_function!=FIND_FUNC(sys_initialize_tls))reject("bootstrap loader recipe/closure mismatch");
  boot_identity(*p);
  {std::string why;if(!bi::equal(p->artifacts,boot_capture(content),why))reject(why);}
  const auto opd=vm::_ref<ppu_func_opd_t>(elf_opd);
  if(ppu.entry_func.addr!=opd.addr||ppu.entry_func.rtoc!=opd.rtoc||!opd.addr||ppu.gpr[13])reject("bootstrap original OPD/TLS changed");
  const auto epoch=boot_epoch(ppu,false);
  {auto lock=boot_lock();
   if(p!=boot_plan||p->born||p->stage!=BootStage::preflight||ppu.cmd_queue.size()||ppu.cmd_queue.peek())reject("bootstrap queue is not original empty Main birth");
   p->target=&ppu;p->id=ppu.id;p->epoch=epoch;p->code=opd.addr;p->toc=opd.rtoc;
   p->tls_address=tls_address;p->tls_file=tls_file;p->tls_memory=tls_memory;p->tls_function=tls_function;p->args=args;p->malloc_page=malloc_page;
   if(args[4]!=ppu.id||args[5]!=tls_address||args[6]!=tls_file||args[7]!=tls_memory)reject("bootstrap parser arguments differ");
   boot_recipe(*p);p->born=true;p->stage=BootStage::published;
  }
  // Real Native producer runs without new FXO/IDM/metadata holds.
  {PublishOwner owner(p.get());native_publish();}
  boot_identity(*p);boot_source(*p,ppu,false);
  {auto lock=boot_lock();if(!p->producer||!p->reserved)reject("bootstrap Native batch did not publish");}
 }catch(...){boot_fail(p);throw;}
}
void bootstrap_producer_v1(ppu_thread& ppu,const cmd64* commands,size_t count) {
 auto p=boot_get();
 try {
  if(p->creator!=std::this_thread::get_id()||boot_publisher!=p.get())reject("unowned bootstrap command producer");
  boot_source(*p,ppu,false);
  auto lock=boot_lock();
  if(!commands||count!=21||p->producer||p->reserved||p->next_head||ppu.cmd_queue.size()||ppu.cmd_queue.peek())reject("bootstrap batch reservation is not unique/empty");
  for(size_t i=0;i<count;++i)if(std::bit_cast<uint64_t>(commands[i])!=p->words[i])reject("bootstrap Native command/argument mismatch");
  p->producer=true;
 }catch(...){boot_fail(p);throw;}
}
bool bootstrap_reserved_v1(ppu_thread& ppu,uint32_t position,size_t count) noexcept {
 std::shared_ptr<BootPlan> p;
 try {
  p=boot_get();
  if(p->creator!=std::this_thread::get_id()||boot_publisher!=p.get())reject("foreign bootstrap reservation");
  boot_source(*p,ppu,false);auto lock=boot_lock();
  if(position||count!=21||!p->producer||p->reserved||ppu.cmd_queue.peek()||ppu.cmd_queue.size()!=21)reject("actual Native queue reservation differs");
  p->reserved=true;return true;
 }catch(...){boot_fail(p);return false;}
}
void bootstrap_consume_v1(ppu_thread& ppu,uint32_t position,const cmd64& command) {
 auto p=boot_get();
 try {
  boot_source(*p,ppu,true);auto lock=boot_lock();
  static constexpr std::array<uint32_t,7> heads={0,1,6,7,16,18,20},sizes={1,5,1,9,2,2,1};
  if(!p->reserved||p->next_head>=heads.size()||position!=heads[p->next_head]||
     std::bit_cast<uint64_t>(command)!=p->words[position]||ppu.cmd_queue.peek()!=position)reject("bootstrap consumer slot/command lineage differs");
  if(position>=7&&p->stage!=BootStage::tls_done)reject("bootstrap entry arguments precede TLS completion");
  if(position<7&&p->stage!=BootStage::published)reject("bootstrap duplicate Native command");
  for(uint32_t i=1;i<sizes[p->next_head];++i)
   if(std::bit_cast<uint64_t>(ppu.cmd_get(i))!=p->words[position+i])reject("bootstrap command tail differs");
  if(position==6)p->hle_permit=true;
  if(position==20)p->entry_permit=true;
  ++p->next_head;
 }catch(...){boot_fail(p);throw;}
}
bool bootstrap_bind_base_v1(const std::array<uint8_t,32>& base,std::string& error) {
 try {
  auto p=boot_get();boot_identity(*p);auto lock=boot_lock();
  if(!p->born||!p->producer||!p->reserved||p->base_bound||std::all_of(base.begin(),base.end(),[](auto x){return !x;}))reject("bootstrap immutable Base birth unavailable");
  p->base=base;p->base_bound=true;error.clear();return true;
 }catch(const std::exception& e){bootstrap_cancel_v1();error=e.what();return false;}
}
void bootstrap_hle_v1(ppu_thread& ppu,uint32_t function,NativeCallV1 body) {
 auto p=boot_get();
 try {
  auto actual_base=boot_actual_base(*p);
  boot_source(*p,ppu,true);boot_identity(*p);boot_source(*p,ppu,true);
  {auto lock=boot_lock();
   if(!body||!p->base_bound||!p->hle_permit||p->stage!=BootStage::published||p->next_head!=3||
      function!=p->tls_function||function!=FIND_FUNC(sys_initialize_tls)||ppu.cmd_queue.peek()!=7||
      ppu.gpr[3]!=p->id||ppu.gpr[4]!=p->tls_address||ppu.gpr[5]!=p->tls_file||ppu.gpr[6]!=p->tls_memory||ppu.gpr[13])
    reject("HLE call lacks exact loader Main TLS one-shot");
   p->hle_permit=false;p->stage=BootStage::tls_active;
  }
  body(); // Only actual immutable Base resource ownership; no metadata hold.
  if(boot_actual_base(*p)!=actual_base)reject("Native Base lifetime changed during TLS");
  boot_identity(*p);boot_source(*p,ppu,true);
  {auto lock=boot_lock();if(p->stage!=BootStage::tls_active||!ppu.gpr[13])reject("Native TLS did not complete");p->stage=BootStage::tls_done;}
 }catch(...){boot_fail(p);throw;}
}
void bootstrap_entry_v1(ppu_thread& ppu,NativeCallV1 body) {
 auto p=boot_get();
 try {
  auto actual_base=boot_actual_base(*p);
  boot_source(*p,ppu,true);boot_identity(*p);boot_source(*p,ppu,true);
  {auto lock=boot_lock();
   if(!body||!p->entry_permit||p->next_head!=7||p->stage!=BootStage::tls_done||ppu.cmd_queue.size()||ppu.cmd_queue.peek()||
      ppu.entry_func.addr!=p->code||ppu.entry_func.rtoc!=p->toc||ppu.gpr[11]!=p->elf_opd||ppu.gpr[12]!=p->malloc_page)
    reject("entry lacks original Main OPD/consumed TLS/empty queue");
   for(size_t i=0;i<8;++i)if(ppu.gpr[3+i]!=p->args[i])reject("original entry arguments changed");
   p->entry_permit=false;p->stage=BootStage::guest;
  }
  body(); // Native fast_call owns its ordinary lifetime; no new metadata hold.
  if(boot_actual_base(*p)!=actual_base)reject("Native Base lifetime changed during entry");
  boot_identity(*p);boot_source(*p,ppu,true);
  {auto lock=boot_lock();if(p->stage!=BootStage::guest)reject("bootstrap entry cancelled");p->stage=BootStage::returned;}
 }catch(...){boot_fail(p);throw;}
}
bool bootstrap_identity_v1(bi::Identity& out,std::string& error) {
 try {
  auto p=boot_get();boot_identity(*p);auto lock=boot_lock();
  if(!p->born||!p->base_bound||p->stage==BootStage::failed)reject("bootstrap compatibility birth incomplete");
  if(!bi::equal(p->artifacts,out,error))return false;
  auto prepared=out;bi::Hash hash;bi::field(hash,"Native-VFS-bootstrap-compat-v1");
  hash.Update(out.domains[3].data(),32);hash.Update(p->semantic.data(),32);hash.Update(p->base.data(),32);
  prepared.domains[3]=hash.Finish();out=prepared;error.clear();return true;
 }catch(const std::exception& e){error=e.what();return false;}
}
} // namespace
