// Restricted internal VFS journal. Native ownership and guest writes belong to its bridge.
#pragma once
#include "emucap_rpcs3_vfs_base.h"
#include "scheduler.h"
#include <map>
#include <atomic>
namespace emucap_rpcs3::vfs {
using Position=DeterministicScheduler::Position;
inline constexpr size_t kMaxRequests=256,kMaxTapeBytes=4u<<20,kMaxHandles=64;
enum class Op:uint8_t {open=1,read=2,close=3};
struct Request {uint64_t id=0;Position issue{};Op op=Op::open;std::string path;uint32_t flags=0,fd=0;uint64_t count=0;};
struct Result {
 int error=0;uint32_t fd=0;std::vector<uint8_t> bytes;
 void swap(Result& other) noexcept {std::swap(error,other.error);std::swap(fd,other.fd);bytes.swap(other.bytes);}
};
struct Entry {Request request;Position delivery{};Result result;};
struct Tape {Digest base{};std::vector<Entry> entries;};
inline bool same(const Position& a,const Position& b){return a.tick==b.tick&&a.actor==b.actor&&a.sequence==b.sequence;}
inline bool same(const Request& a,const Request& b){return a.id==b.id&&same(a.issue,b.issue)&&a.op==b.op&&a.path==b.path&&a.flags==b.flags&&a.fd==b.fd&&a.count==b.count;}
inline bool after(const Position& a,const Position& b){return a.tick>b.tick||(a.tick==b.tick&&a.sequence>b.sequence);}
inline bool normalize(Request& request,std::string& error) {
 if(!request.id||!request.issue.actor)return reject(error,"VFS request lacks logical identity/real actor");
 if(request.op==Op::open){
  if(request.fd||request.count)return reject(error,"VFS open carries unrelated arguments");
  Canonical canonical;if(!canonical_path(request.path,canonical,error))return false;
  request.path="/emucap_ro"+(canonical.relative.empty()?std::string{}:"/"+canonical.relative);
  if(canonical.directory)request.path+='/';
 }else if(request.op==Op::read||request.op==Op::close){
  if(!request.path.empty()||request.flags||request.count>kMaxBytes||(request.op==Op::close&&request.count))
   return reject(error,"VFS descriptor request shape/bound invalid");
 }else return reject(error,"VFS operation outside read-only contract");
 error.clear();return true;
}
class Session {
 struct Reader {
  Binding binding;pid_t owner=::getpid();
  explicit Reader(Binding b):binding(std::move(b)){binding.fd=-1;}
  ~Reader(){owned_close(binding,owner);}
 };
 struct Handle {std::string name;uint64_t offset=0;std::shared_ptr<Reader> reader;};
 using Handles=std::map<uint32_t,Handle>;
 struct Birth {};
 std::shared_ptr<const Birth> birth_=std::make_shared<Birth>();
 std::shared_ptr<Base> base_;std::map<std::string,Binding> files_;Handles handles_;
 Tape tape_;bool replay_=false,terminal_=false;size_t cursor_=0,byte_count_=0;
 std::optional<Request> pending_;std::optional<uint64_t> publishing_;
 std::shared_ptr<std::atomic<bool>> active_work_;pid_t owner_=::getpid();
 explicit Session(std::shared_ptr<Base> base):base_(std::move(base)){for(const auto& f:base_->bindings())files_.emplace(f.name,f);tape_.base=base_->identity();tape_.entries.reserve(kMaxRequests);}
 static int path_error(const Request& request,const std::map<std::string,Binding>& files,const std::set<std::string>& dirs,std::string& name) {
  Canonical path;std::string ignored;if(!canonical_path(request.path,path,ignored))return EINVAL;name=path.relative;
  for(auto slash=name.find('/');slash!=std::string::npos;slash=name.find('/',slash+1)){
   const auto parent=name.substr(0,slash);if(files.count(parent))return ENOTDIR;if(!dirs.count(parent))return ENOENT;
  }
  if(name.empty()||dirs.count(name))return EISDIR;
  if(!files.count(name))return ENOENT;
  return path.directory?ENOTDIR:0;
 }
 uint32_t free_fd(const Handles& handles)const {for(uint32_t fd=3;fd<3+kMaxHandles;++fd)if(!handles.count(fd))return fd;return 0;}
 bool apply(const Request& request,const Result& result,Handles& handles,std::string& error)const {
  if(result.error<0||(!result.bytes.empty()&&request.op!=Op::read))return reject(error,"VFS result shape invalid");
  if(request.op==Op::open){
   std::string name;int expected=request.flags?EROFS:path_error(request,files_,base_->directories(),name);
   const auto fd=free_fd(handles);if(!expected&&!fd)expected=EMFILE;
   if(expected){if(result.error!=expected||result.fd)return reject(error,"VFS recorded open error differs from profile");return true;}
   if(result.error){if(result.fd||(result.error!=EMFILE&&result.error!=ENFILE&&result.error!=ENOMEM&&result.error!=EIO))return reject(error,"VFS recorded backend open error invalid");return true;}
   if(result.fd!=fd)return reject(error,"VFS recorded logical descriptor differs");
   Handle handle;handle.name=name;handles.emplace(fd,std::move(handle));return true;
  }
  if(result.fd)return reject(error,"VFS descriptor result unexpectedly allocates descriptor");
  const auto found=handles.find(request.fd);
  if(found==handles.end()){if(result.error!=EBADF||!result.bytes.empty())return reject(error,"VFS recorded invalid descriptor result differs");return true;}
  if(request.op==Op::close){
   if(result.error!=0&&result.error!=EIO)return reject(error,"VFS recorded close error invalid");
   handles.erase(found);return true;
  }
  if(result.error){if(result.error!=EIO||!result.bytes.empty())return reject(error,"VFS recorded read error invalid");return true;}
  const auto available=files_.at(found->second.name).size-found->second.offset;
  if(result.bytes.size()!=std::min<uint64_t>(available,request.count))return reject(error,"VFS recorded read differs from actual immutable extent/request");
  found->second.offset+=result.bytes.size();return true;
 }
 bool ready(std::string& error)const {
  if(terminal_||owner_!=::getpid())return reject(error,"VFS session cancelled/foreign process");
  return true;
 }
public:
 // Private construction and actual retained Reader/Base resources: this object
 // executes the backend once without consulting or mutating Session's state.
 class Work {
  friend class Session;
  enum class Phase {prepared,executed,committed,failed};
  Phase phase_=Phase::prepared;
  std::shared_ptr<const Birth> birth_;
  std::shared_ptr<std::atomic<bool>> active_;
  std::shared_ptr<Base> base_;
  std::shared_ptr<Reader> reader_;
  Handles next_;Entry entry_;Result output_;bool replay_=false;
  pid_t owner_=::getpid();std::thread::id thread_=std::this_thread::get_id();
  Work()=default;
  bool retained(std::string& error)const {
   return (owner_==::getpid()&&thread_==std::this_thread::get_id()&&active_&&active_->load())
     ||reject(error,"VFS backend work cancelled/foreign process/thread");
  }
 public:
  Work(const Work&)=delete;Work& operator=(const Work&)=delete;
  bool execute(std::string& error) {
   if(phase_!=Phase::prepared||!retained(error))return reject(error,"VFS backend work unavailable/already executed");
   phase_=Phase::failed; // No implicit retry can duplicate a close/open effect.
   if(!replay_){
    if(!base_->validate(error))return false;
    const auto& request=entry_.request;
    if(!entry_.result.error&&reader_){
     if(request.op==Op::open){
      const int host=base_->open_reader(reader_->binding.name,error);
      if(host<0){
       const int code=errno;
       entry_.result.error=(code==EMFILE||code==ENFILE||code==ENOMEM)?code:EIO;
       entry_.result.fd=0;next_.erase(output_.fd);
      }else reader_->binding.fd=host;
     }else {
      if(!actual(reader_->binding,error))return false;
      if(request.op==Op::read){
       const auto offset=next_.at(request.fd).offset;
       ssize_t got;do{got=::pread(reader_->binding.fd,entry_.result.bytes.data(),entry_.result.bytes.size(),static_cast<off_t>(offset));}while(got<0&&errno==EINTR);
       if(got<0){entry_.result.error=EIO;entry_.result.bytes.clear();}
       else {
        entry_.result.bytes.resize(static_cast<size_t>(got));
        next_.at(request.fd).offset+=static_cast<uint64_t>(got);
       }
       if(!actual(reader_->binding,error))return false;
      }else {
       const int fd=reader_->binding.fd;
       const int result=::close(fd);reader_->binding.fd=-1; // Linux close consumes the descriptor even on EINTR.
       if(result)entry_.result.error=EIO;
      }
     }
    }
    output_.error=entry_.result.error;output_.fd=entry_.result.fd;
    output_.bytes.resize(entry_.result.bytes.size());
    std::copy(entry_.result.bytes.begin(),entry_.result.bytes.end(),output_.bytes.begin());
   }
   if(!retained(error))return false;
   phase_=Phase::executed;error.clear();return true;
  }
 };
 Session(const Session&)=delete;Session& operator=(const Session&)=delete;
 // Retained Work may outlive this origin; revoke it before releasing resources.
 ~Session() noexcept {cancel();}
 static bool record(const std::shared_ptr<Base>& base,std::unique_ptr<Session>& out,std::string& error){
  if(out||!base||!base->validate(error))return reject(error,"VFS record base unavailable/holder occupied");
  auto session=std::unique_ptr<Session>(new Session(base));out=std::move(session);error.clear();return true;
 }
 static bool replay(const std::shared_ptr<Base>& base,const Tape& tape,std::unique_ptr<Session>& out,std::string& error){
  if(out||!base||!base->validate(error)||tape.base!=base->identity()||tape.entries.size()>kMaxRequests)
   return reject(error,"VFS replay base/limit/holder mismatch");
  auto session=std::unique_ptr<Session>(new Session(base));Handles state;size_t bytes=0;Position last{};
  for(size_t i=0;i<tape.entries.size();++i){
   const auto& entry=tape.entries[i];auto normalized=entry.request;
   if(!normalize(normalized,error)||!same(normalized,entry.request)||entry.request.id!=i+1||
      (i&&!after(entry.request.issue,last))||entry.delivery.tick!=entry.request.issue.tick||
      entry.delivery.actor!=entry.request.issue.actor||entry.delivery.sequence<=entry.request.issue.sequence||
      entry.result.bytes.size()>kMaxTapeBytes-bytes||!session->apply(entry.request,entry.result,state,error))
    return reject(error,"VFS replay journal invalid/noncanonical");
   bytes+=entry.result.bytes.size();last=entry.delivery;
  }
  session->tape_=tape;session->tape_.entries.reserve(kMaxRequests);session->replay_=true;session->byte_count_=bytes;
  out=std::move(session);error.clear();return true;
 }
 uint64_t next_id()const{return (replay_?cursor_:tape_.entries.size())+1;}
 bool issue(Request request,std::string& error){
  if(!ready(error)||pending_||publishing_||!normalize(request,error))return reject(error,"VFS request unavailable/invalid");
  const size_t index=replay_?cursor_:tape_.entries.size();
  if(index>=kMaxRequests||request.id!=index+1||(index&&!after(request.issue,tape_.entries[index-1].delivery)))
   return reject(error,"VFS request logical order/bound invalid");
  if(replay_&&(index>=tape_.entries.size()||!same(request,tape_.entries[index].request)))
   return reject(error,"VFS replay request mismatch/exhaustion");
  if(!replay_&&request.count>kMaxTapeBytes-byte_count_)return reject(error,"VFS journal byte reservation exceeded");
  pending_=std::move(request);error.clear();return true;
 }
 bool prepare(Position position,std::unique_ptr<Work>& out,std::string& error){
  if(!ready(error)||!pending_||active_work_||out)return reject(error,"VFS delivery has no available request/work holder");
  const auto& request=*pending_;
  if(position.tick!=request.issue.tick||position.actor!=request.issue.actor||position.sequence<=request.issue.sequence)
   return reject(error,"VFS delivery lacks distinct same-tick causal position");
  if(replay_&&!same(position,tape_.entries[cursor_].delivery))return reject(error,"VFS replay delivery mismatch");
  auto work=std::unique_ptr<Work>(new Work);
  work->birth_=birth_;work->active_=std::make_shared<std::atomic<bool>>(true);work->base_=base_;
  work->entry_.request=request;work->entry_.delivery=position;work->next_=handles_;work->replay_=replay_;
  if(replay_){
   work->entry_.result=tape_.entries[cursor_].result;
   if(!apply(request,work->entry_.result,work->next_,error))return false;
   work->output_=work->entry_.result;
  }else if(request.op==Op::open){
   std::string name;work->entry_.result.error=request.flags?EROFS:path_error(request,files_,base_->directories(),name);
   const auto fd=free_fd(handles_);if(!work->entry_.result.error&&!fd)work->entry_.result.error=EMFILE;
   if(!work->entry_.result.error){
    work->entry_.result.fd=fd;
    if(!apply(request,work->entry_.result,work->next_,error))return false;
    work->reader_=std::make_shared<Reader>(files_.at(name));work->next_.at(fd).reader=work->reader_;
   }
   work->output_=work->entry_.result;
  }else {
   const auto found=handles_.find(request.fd);
   if(found==handles_.end())work->entry_.result.error=EBADF;
   else {
    work->reader_=found->second.reader;
    if(!work->reader_)return reject(error,"VFS live handle lacks retained actual reader");
    if(request.op==Op::read){
     const auto want=static_cast<size_t>(std::min<uint64_t>(request.count,files_.at(found->second.name).size-found->second.offset));
     work->entry_.result.bytes.resize(want);work->output_.bytes.resize(want);
    }else if(!apply(request,work->entry_.result,work->next_,error))return false;
   }
   work->output_.error=work->entry_.result.error;
  }
  active_work_=work->active_;out=std::move(work);error.clear();return true;
 }
private:
 bool commit_impl(Work& work,Position position,Result& out,bool pending_publication,std::string& error) {
  if(!ready(error)||!pending_||work.phase_!=Work::Phase::executed||work.birth_!=birth_||
     work.active_!=active_work_||!work.retained(error)||!same(work.entry_.request,*pending_)||!same(work.entry_.delivery,position))
   return reject(error,"VFS commit work/origin/causal position invalid");
  if(!replay_){byte_count_+=work.entry_.result.bytes.size();tape_.entries.push_back(std::move(work.entry_));}
  else ++cursor_;
  const auto id=pending_->id;handles_.swap(work.next_);pending_.reset();
  work.active_->store(false);active_work_.reset();work.phase_=Work::Phase::committed;
  if(pending_publication)publishing_=id;
  out.swap(work.output_);error.clear();return true;
 }
public:
 bool commit(Work& work,Position position,Result& out,std::string& error){return commit_impl(work,position,out,false,error);}
 bool commit_pending(Work& work,Position position,Result& out,std::string& error){return commit_impl(work,position,out,true,error);}
 bool finish_publication(uint64_t id,std::string& error){
  if(!ready(error)||!publishing_||*publishing_!=id)return reject(error,"VFS guest publication completion differs");
  publishing_.reset();error.clear();return true;
 }
 // Convenience only for component consumers which have no Native locks.
 bool deliver(Position position,Result& out,std::string& error){
  std::unique_ptr<Work> work;
  return prepare(position,work,error)&&work->execute(error)&&commit(*work,position,out,error);
 }
 bool snapshot(Tape& out,std::string& error)const {
  if(!ready(error)||pending_||publishing_||active_work_)return reject(error,"VFS snapshot at incomplete request/guest publication");
  Tape result=tape_;if(replay_)result.entries.resize(cursor_);
  out=std::move(result);error.clear();return true;
 }
 bool continue_record(std::string& error){
  if(!ready(error)||!replay_||pending_||publishing_||active_work_||cursor_!=tape_.entries.size())return reject(error,"VFS continuation before validated prefix completion");
  if(!base_->validate(error))return false;
  Handles next=handles_;
  for(auto& item:next){
   auto reader=std::make_shared<Reader>(files_.at(item.second.name));
   const int fd=base_->open_reader(item.second.name,error);if(fd<0)return false;
   reader->binding.fd=fd;item.second.reader=std::move(reader);
  }
  handles_.swap(next);replay_=false;error.clear();return true;
 }
 void cancel() noexcept {terminal_=true;if(active_work_)active_work_->store(false);active_work_.reset();pending_.reset();}
};
} // namespace emucap_rpcs3::vfs
