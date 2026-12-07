// Ordinary active PPU syscall frames, never a fabricated frozen snapshot.
#include "stdafx.h"
#ifndef EMUCAP_RPCS3_NATIVE_VFS_V1
#error Native VFS module requires explicit compiled ABI v1
#endif
#include "native_vfs.h"
#include "../host/emucap_rpcs3_vfs_codec.h"
#include "native_scheduler.h"
#include "native_cpu_source.h"
#include "native_fxo_lifetime.h"
#include "native_mcp_input.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include <shared_mutex>
#include <mutex>
#include <cstring>
#include <stdexcept>
namespace emucap_rpcs3::native_vfs {
namespace {
namespace v=vfs;
[[noreturn]] void reject(const std::string& why){throw std::runtime_error("unsupported internal Native VFS: "+why);}
struct Runtime {
 std::mutex mutex;std::shared_ptr<v::Base> base;std::shared_ptr<v::Session> session;
 bool initialized=false,closed=false;
};
Runtime& runtime(){static auto* value=new Runtime;return *value;}
v::Position position(){const auto p=native_scheduler::checkpoint();return {p.tick,p.actor,p.sequence};}
// Concrete actor origin: real FXO exclusion, actual IDM lock/object, Native
// TLS PPU identity and physical Core ownership. No pause/ACK acquisition.
class SourceActor {
 native_fxo_lifetime::Reader fxo_;
 std::shared_lock<::shared_mutex> idm_;
 ppu_thread* source_;
 const std::thread::id owner_=std::this_thread::get_id();
public:
 explicit SourceActor(ppu_thread& source):idm_(id_manager::g_mutex,std::defer_lock),source_(&source){
  std::string error;if(!native_fxo_lifetime::try_read(fxo_,error))reject(error);
  if(!idm_.try_lock())reject("source IDM cut busy; never wait under Native locks");
  verify();
 }
 ~SourceActor(){if(owner_!=std::this_thread::get_id())std::terminate();}
 void verify()const {
  if(owner_!=std::this_thread::get_id()||!fxo_.valid()||!idm_.owns_lock()||
     cpu_thread::get_current<cpu_thread>()!=static_cast<cpu_thread*>(source_))
   reject("actual source FXO/IDM/TLS ownership revoked");
  if(source_->get_class()!=thread_class::ppu||!native_scheduler::physical_owner(source_->id)||Emu.DeserialManager())
   reject("source is not its admitted PPU Core owner");
  const auto* actual=idm::check_unlocked<named_thread<ppu_thread>>(source_->id);
  if(!actual||static_cast<const ppu_thread*>(actual)!=source_)reject("source PPU differs from retained IDM object");
 }
};
class Frame {
 SourceActor actor_;std::unique_lock<std::mutex> writer_;std::shared_ptr<v::Session> session_;
public:
 explicit Frame(ppu_thread& source):actor_(source),writer_(runtime().mutex,std::try_to_lock){
  if(!writer_.owns_lock()||!runtime().initialized||runtime().closed||!runtime().session)reject("Session writer unavailable");
  session_=runtime().session;verify();
 }
 void verify()const {actor_.verify();if(!writer_.owns_lock()||runtime().closed||runtime().session!=session_)reject("actual Session writer/session revoked");}
 const std::shared_ptr<v::Session>& session()const{return session_;}
};
struct Call {
 inline static thread_local Call* current=nullptr;
 ppu_thread* source;std::shared_ptr<v::Session> session;uint64_t id=0,read_count=0;uint32_t read_buffer=0;v::Op op=v::Op::open;bool copy_sudo=false;v::Result result;bool delivered=false,finished=false;
 explicit Call(ppu_thread& ppu):source(&ppu){if(current)reject("nested VFS syscall");current=this;}
 ~Call(){if(current!=this)std::terminate();current=nullptr;}
 void finish(){
  Frame frame(*source);if(frame.session()!=session)reject("guest publication has a different Session");
  std::string error;if(!session->finish_publication(id,error))reject(error);frame.verify();finished=true;
 }
};
void run(Call& call,v::Request request){
 {
  Frame frame(*call.source);call.session=frame.session();call.id=call.session->next_id();
  request.id=call.id;request.issue=position();call.op=request.op;std::string error;
  if(!call.session->issue(std::move(request),error))reject(error);frame.verify();
 } // NO FXO/IDM/Session locks enter Core drain or any backend call.
 std::string error;if(!native_scheduler::vfs_turn(*call.source,call.id,error)||!call.delivered)reject(error.empty()?"VFS event did not deliver":error);
 // Earlier event service may have called check_state/reacquire. Restore the
 // actual ordinary syscall VM/cpu-counter state before Native copy/fault.
 lv2_obj::prepare_for_sleep(*call.source);
 {SourceActor actor(*call.source);actor.verify();}
}
CellError cell_error(int code){
 switch(code){
 case 0:return static_cast<CellError>(0);case EBADF:return CELL_EBADF;case ENOENT:return CELL_ENOENT;
 case ENOTDIR:return CELL_ENOTDIR;case EISDIR:return CELL_EISDIR;case EROFS:return CELL_EROFS;
 case EMFILE:return CELL_EMFILE;case ENFILE:return CELL_ENFILE;case ENOMEM:return CELL_ENOMEM;
 default:return CELL_EIO;
 }
}
}
bool requested(){
 static const bool value=[]{
  const char* mode=std::getenv("EMUCAP_RPCS3_VFS_PROFILE");
  if(!mode){
   if(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF")||std::getenv("EMUCAP_RPCS3_VFS_BASE"))reject("VFS artifacts without explicit profile");
   return false;
  }
  if(std::strcmp(mode,"sealed-readonly-direct-v1"))reject("unknown VFS profile");
  return true;
 }();return value;
}
bool allowed_syscall(uint64_t code){return !requested()||code==3||code==41||code==801||code==802||code==804;}
bool initialize(std::string& error){
 if(!requested()){error.clear();return true;}
 if(!emucap_rpcs3_vfs_build_v1()||!native_scheduler::enabled()||!native_mcp_input::requested()||!native_fxo_lifetime::enabled()||
    g_cfg.core.ppu_decoder!=ppu_decoder_type::_static||!dispatch_guard_installed_v1()||!syscall_guard_installed_v1())
  return v::reject(error,"VFS requires actual guarded static-PPU/MCP/FXO profile");
 if(g_cfg.net.net_active.get()!=np_internet_status::disabled||g_cfg.net.psn_status.get()!=np_psn_status::disabled||g_cfg.net.upnp_enabled)
  return v::reject(error,"VFS direct-syscall profile requires actual offline/PSN-disabled/UPNP-disabled config");
 {std::lock_guard lock(runtime().mutex);if(runtime().initialized||runtime().closed)return v::reject(error,"VFS initialize is single-use");}
 const char* replay=std::getenv("EMUCAP_RPCS3_REPLAY");
 if(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF")||(replay&&*replay))
  return v::reject(error,"Native VFS checkpoint journal integration pending; restart replay rejected before materialization");
 std::shared_ptr<v::Base> base;std::unique_ptr<v::Session> session;
 const char* source=std::getenv("EMUCAP_RPCS3_VFS_BASE");
 if(!source||!*source)return v::reject(error,"VFS actual immutable base source missing");
 if(!v::Base::capture(source,base,error))return false;
 if(!v::Session::record(base,session,error))return false;
 if(!bootstrap_bind_base_v1(base->identity(),error))return false;
 std::shared_ptr<v::Session> prepared(std::move(session));
 {std::lock_guard lock(runtime().mutex);if(runtime().initialized||runtime().closed)return v::reject(error,"VFS initialization raced shutdown");
  runtime().base=std::move(base);runtime().session=std::move(prepared);runtime().initialized=true;}
 error.clear();return true;
}
void shutdown(){
 if(!requested())return;
 bootstrap_cancel_v1();std::shared_ptr<v::Session> session;std::shared_ptr<v::Base> base;
 {std::lock_guard lock(runtime().mutex);runtime().closed=true;session=std::move(runtime().session);base=std::move(runtime().base);}
 // Actual private FDs close only after the last local Work/Call references,
 // outside Native/IDM/Session locks and in the owning process.
}
bool bind_identity(emucap_rpcs3_replay::identity::Identity& out,std::string& error){
 if(!requested()){error.clear();return true;}std::shared_ptr<v::Base> base;
 {std::lock_guard lock(runtime().mutex);if(!runtime().initialized||runtime().closed||!runtime().base)return v::reject(error,"VFS identity lacks actual initialized base");base=runtime().base;}
 if(!base->validate(error))return false;
 auto candidate=out;if(!bootstrap_identity_v1(candidate,error))return false;v::Hash hash;v::field(hash,"RPC-VFS-sealed-readonly-direct-v1");
 hash.Update(candidate.domains[3].data(),candidate.domains[3].size());hash.Update(base->identity().data(),base->identity().size());
 candidate.domains[3]=hash.Finish();out=candidate;error.clear();return true;
}
void check_dispatch(ppu_thread& source,ppu_intrp_func_t actual,const std::function<ppu_intrp_func_t()>& decode,ppu_intrp_func_t fallback){
 if(!requested())return;SourceActor actor(source);
 if(!decode)reject("actual decoder accessor unavailable");const auto expected=decode();actor.verify();
 if(!actual||!expected||(actual!=expected&&actual!=fallback))reject("HLE/far-Native/uncovered dispatch rejected before effects");
}
bool deliver(ppu_thread& source,uint64_t id,uint64_t deadline,std::string& error){
 auto* call=Call::current;
 if(!requested()||!call||call->source!=&source||call->id!=id||call->delivered||deadline!=position().tick)
  return v::reject(error,"VFS event lacks its actual PPU syscall request");
 // Earlier timer/vblank/RSX events can readmit the Native cpu_counter.
 lv2_obj::prepare_for_sleep(source);
 std::unique_ptr<v::Session::Work> work;v::Position delivery{};
 {
  Frame frame(source);if(frame.session()!=call->session)return v::reject(error,"VFS delivery Session changed");
  delivery=position();
  if(call->op==v::Op::read){
   const uint64_t region=call->read_buffer>>28,region_end=(uint64_t(call->read_buffer)+call->read_count)>>28;
   call->copy_sudo=call->read_count&&region==region_end&&(region==0||region==0xD)&&
     vm::check_addr(call->read_buffer,vm::page_writable,static_cast<u32>(call->read_count));
  }
  if(!call->session->prepare(delivery,work,error))return false;frame.verify();
 }
 if(!work->execute(error))return false; // Actual POSIX, no Native/Session lock.
 {
  Frame frame(source);if(frame.session()!=call->session)return v::reject(error,"VFS post-backend Session changed");
  if(!call->session->commit_pending(*work,position(),call->result,error))return false;frame.verify();call->delivered=true;
 }
 error.clear();return true;
}
bool deliver(cpu_thread& source,uint64_t id,uint64_t deadline,std::string& error){
 if(source.get_class()!=thread_class::ppu)return v::reject(error,"SPU cannot deliver the PPU-only VFS domain");
 auto* actual=cpu_thread::get_current<ppu_thread>();
 if(!actual||static_cast<cpu_thread*>(actual)!=&source)return v::reject(error,"VFS generic source differs from actual TLS PPU");
 return deliver(*actual,id,deadline,error);
}
error_code fs_open(ppu_thread& source,const std::string& path,s32 flags,vm::ptr<u32> output){
 v::Canonical canonical;std::string error;if(!v::canonical_path(path,canonical,error))return CELL_ENOTSUP;
 Call call(source);v::Request request;request.op=v::Op::open;request.path=path;request.flags=static_cast<uint32_t>(flags);run(call,std::move(request));
 const auto result=cell_error(call.result.error);
 if(result==CELL_OK){source.check_state();*output=call.result.fd;} // Exact Native fault/return order.
 call.finish();return result;
}
error_code fs_read(ppu_thread& source,u32 fd,vm::ptr<void> buffer,u64 count,vm::ptr<u64> nread){
 if(!nread)return CELL_EFAULT;
 if(!buffer){nread.try_write(0);return CELL_EFAULT;}
 if(count>65536||uint64_t(buffer.addr())+count>(uint64_t{1}<<32))return CELL_ENOTSUP;
 Call call(source);
 // At delivery, after earlier events and BEFORE backend read, choose the
 // actual op_read route. 64KiB makes fallback one Native read/copy block.
 call.read_buffer=buffer.addr();call.read_count=count;
 v::Request request;request.op=v::Op::read;request.fd=fd;request.count=count;run(call,std::move(request));
 if(call.result.error==EBADF){nread.try_write(0);call.finish();return CELL_EBADF;}
 // Backend offset is already advanced. No new lock spans this ordinary Native
 // memcpy/pagefault path or check_state. A fault may wait/abort, not become an
 // invented EFAULT result. Until final nread succeeds, Session snapshot rejects.
 if(!call.result.bytes.empty())std::memcpy(call.copy_sudo?static_cast<void*>(vm::get_super_ptr(buffer.addr())):buffer.get_ptr(),call.result.bytes.data(),call.result.bytes.size());
 source.check_state();*nread=call.result.bytes.size();
 const auto result=call.result.error?CELL_EFSSPECIFIC:CELL_OK;call.finish();return result;
}
error_code fs_close(ppu_thread& source,u32 fd){
 Call call(source);v::Request request;request.op=v::Op::close;request.fd=fd;run(call,std::move(request));
 // Original sys_fs_close consumes its handle and ignores the host close status.
 const auto result=call.result.error==EBADF?CELL_EBADF:CELL_OK;call.finish();return result;
}
} // namespace emucap_rpcs3::native_vfs

#include "native_vfs_bootstrap_impl.h"
