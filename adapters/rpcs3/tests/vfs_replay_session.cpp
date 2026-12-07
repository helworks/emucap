#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstdarg>
#include <sys/wait.h>
#include "emucap_rpcs3_vfs_codec.h"
#include "emucap_rpcs3_vfs_session.h"
namespace fs=std::filesystem;
using namespace emucap_rpcs3::vfs;
bool watching=false;
struct Calls {unsigned open=0,read=0,close=0,metadata=0,other=0;};
Calls calls;
extern "C" int __real_open(const char*,int,...);
extern "C" ssize_t __real_pread(int,void*,size_t,off_t);
extern "C" int __real_close(int);
extern "C" int __real_fstat(int,struct stat*);
extern "C" int __real_fcntl(int,int,...);
extern "C" int __wrap_open(const char* p,int flags,...){if(watching)++calls.open;return __real_open(p,flags);}
extern "C" ssize_t __wrap_pread(int f,void* b,size_t n,off_t o){if(watching)++calls.read;return __real_pread(f,b,n,o);}
extern "C" int __wrap_close(int f){if(watching)++calls.close;return __real_close(f);}
extern "C" int __wrap_fstat(int f,struct stat* info){if(watching)++calls.metadata;return __real_fstat(f,info);}
extern "C" int __wrap_fcntl(int f,int command,...){
 if(watching)++calls.metadata;
 if(command==F_GETFD||command==F_GET_SEALS)return __real_fcntl(f,command);
 if(command==F_SETFD||command==F_ADD_SEALS||command==F_DUPFD_CLOEXEC||command==F_DUPFD){
  va_list args;va_start(args,command);const int value=va_arg(args,int);va_end(args);return __real_fcntl(f,command,value);
 }
 std::abort();
}
unsigned checks=0;
void check(bool v,const char* why){++checks;if(!v)throw std::runtime_error(why);}
void put(const fs::path& p,const std::string& bytes){fs::create_directories(p.parent_path());std::ofstream f(p);f<<bytes;}
Request req(uint64_t id,Op op,std::string path={},uint32_t fd=0,uint64_t count=0){return {id,{20,0x1000001,id*2},op,std::move(path),0,fd,count};}
Position delivered(uint64_t id){return {20,0x1000001,id*2+1};}
int main(int argc,char** argv){
 try{
 std::string error;
 if(argc==2&&std::string(argv[1])=="adopt-session"){
  std::shared_ptr<Base> retained;check(Base::inherit(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"),retained,error),"actual descriptor adoption after exec");
  const std::string hex=std::getenv("EMUCAP_RPCS3_VFS_TAPE_TEST");std::vector<uint8_t> encoded;
  for(size_t i=0;i<hex.size();i+=2)encoded.push_back(static_cast<uint8_t>(std::stoul(hex.substr(i,2),nullptr,16)));
  Tape tape;check(decode_tape(encoded,tape,error),"actual wire after exec");std::unique_ptr<Session> replay;
  check(Session::replay(retained,tape,replay,error),"actual retained base bound to journal");Result result;
  watching=true;const auto before=calls;
  check(replay->issue(req(1,Op::open,"/emucap_ro/dir/data"),error)&&replay->deliver(delivered(1),result,error),"exec prefix open");
  check(replay->issue(req(2,Op::read,{},3,2),error)&&replay->deliver(delivered(2),result,error)&&result.bytes==std::vector<uint8_t>({'h','e'}),"exec prefix read");
  watching=false;
  check(calls.open==before.open&&calls.read==before.read&&calls.close==before.close&&calls.metadata==before.metadata,"exec prefix zero actual covered backend calls");
  check(replay->continue_record(error),"exec continuation actual reader");
  check(replay->issue(req(3,Op::read,{},3,8),error)&&replay->deliver(delivered(3),result,error)&&result.bytes==std::vector<uint8_t>({'l','l','o'}),"exec continuation actual offset");
  std::cout<<"VFS session exec checks="<<checks<<" PASS"<<std::endl;return 43;
 }
 check(argc==2,"fixture root");const fs::path root=argv[1];put(root/"base/dir/data","hello");fs::create_directories(root/"base/empty");
 std::shared_ptr<Base> base;check(Base::capture(root/"base",base,error),"capture");
 std::unique_ptr<Session> record;check(Session::record(base,record,error),"record session");
 Result result;watching=true;
 check(record->issue(req(1,Op::open,"/emucap_ro/dir/data"),error)&&record->deliver(delivered(1),result,error),"record actual open");
 check(result.error==0&&result.fd==3,"stable logical FD, independent actual host FD");
 check(record->issue(req(2,Op::read,{},3,2),error)&&record->deliver(delivered(2),result,error)&&std::string(result.bytes.begin(),result.bytes.end())=="he","actual partial read");
 check(record->issue(req(3,Op::read,{},3,9),error)&&record->deliver(delivered(3),result,error)&&std::string(result.bytes.begin(),result.bytes.end())=="llo","actual EOF partial");
 check(record->issue(req(4,Op::close,{},3),error)&&record->deliver(delivered(4),result,error)&&result.error==0,"actual close");
 watching=false;
 check(calls.open==1&&calls.read==2&&calls.close==1,"real OS wrapper witness record open/read/close delegates kernel");
 Tape tape;check(record->snapshot(tape,error)&&tape.entries.size()==4&&tape.base==base->identity(),"snapshot binds actual immutable base");
 std::unique_ptr<Session> replay;check(Session::replay(base,tape,replay,error),"replay admission");
 const auto before=calls;watching=true;
 Result sentinel;sentinel.fd=99;sentinel.bytes={88};
 check(!replay->issue(req(1,Op::open,"/emucap_ro/empty"),error),"mismatched request rejects before OS/queue");
 check(replay->issue(req(1,Op::open,"/emucap_ro/dir/data"),error),"matching request remains admissible");
 check(!replay->deliver({20,0x1000001,2},sentinel,error)&&sentinel.fd==99&&sentinel.bytes==std::vector<uint8_t>{88},"bad delivery preserves caller output and pending request");
 check(replay->deliver(delivered(1),result,error)&&result.fd==3,"replay logical open");
 check(replay->issue(req(2,Op::read,{},3,2),error)&&replay->deliver(delivered(2),result,error)&&result.bytes==std::vector<uint8_t>({'h','e'}),"replay recorded read");
 check(!replay->continue_record(error),"early continuation rejected");
 check(replay->issue(req(3,Op::read,{},3,9),error)&&replay->deliver(delivered(3),result,error)&&result.bytes==std::vector<uint8_t>({'l','l','o'}),"replay second read");
 check(replay->issue(req(4,Op::close,{},3),error)&&replay->deliver(delivered(4),result,error),"replay close");
 check(!replay->issue(req(5,Op::open,"/emucap_ro/dir/data"),error),"prefix exhaustion never falls back to host");
 watching=false;
 check(calls.open==before.open&&calls.read==before.read&&calls.close==before.close&&calls.metadata==before.metadata,"prefix ZERO covered real OS calls including actual fstat/fcntl");
 check(replay->continue_record(error),"explicit continuation after complete prefix");
 check(replay->issue(req(5,Op::open,"/emucap_ro/dir/data"),error)&&replay->deliver(delivered(5),result,error)&&result.fd==3,"continuation logical FD reuse");
 // A live handle at the checkpoint must continue at the journaled guest offset.
 Tape live=tape;live.entries.resize(2);std::unique_ptr<Session> live_replay;
 check(Session::replay(base,live,live_replay,error),"live-handle prefix");
 check(live_replay->issue(req(1,Op::open,"/emucap_ro/dir/data"),error)&&live_replay->deliver(delivered(1),result,error),"live prefix open");
 check(live_replay->issue(req(2,Op::read,{},3,2),error)&&live_replay->deliver(delivered(2),result,error),"live prefix read");
 check(live_replay->continue_record(error),"reconstruct actual live reader only after prefix");
 check(live_replay->issue(req(3,Op::read,{},3,8),error)&&live_replay->deliver(delivered(3),result,error)&&result.bytes==std::vector<uint8_t>({'l','l','o'}),"continuation starts at recorded logical offset");
 // A Native bridge must release all of its locks between prepare/execute/commit.
 // Work is an actual resource-owning object, never a caller-supplied held bool.
 std::unique_ptr<Session> staged;check(Session::record(base,staged,error),"split-phase record");
 check(staged->issue(req(1,Op::open,"/emucap_ro/dir/data"),error),"split issue");
 std::unique_ptr<Session::Work> work;
 check(staged->prepare(delivered(1),work,error),"split prepare");
 Tape blocked;check(!staged->snapshot(blocked,error),"inflight work blocks snapshot");
 check(work->execute(error),"split execute performs actual OS open");
 check(!staged->commit(*work,{20,0x1000001,99},sentinel,error)&&sentinel.fd==99,"causal position changed while backend executing rejects commit");
 check(staged->commit_pending(*work,delivered(1),result,error)&&result.fd==3,"split real commit leaves guest publication pending");
 check(!staged->snapshot(blocked,error)&&!staged->issue(req(2,Op::close,{},3),error),"actual guest-copy publication phase blocks snapshot and next request");
 check(!staged->finish_publication(2,error),"wrong completion id rejects");
 check(staged->finish_publication(1,error)&&staged->snapshot(blocked,error),"correct native copy completion unblocks snapshot");
 check(!work->execute(error),"backend work is exactly once");
 // Destroying the originating Session revokes prepared work even when its
 // actual Base/Reader resources remain retained by the Work object.
 auto orphan=[&](Op op,bool prefix){
  std::unique_ptr<Session> owner;
  check(prefix?Session::replay(base,tape,owner,error):Session::record(base,owner,error),"orphan origin");
  uint64_t id=1;
  if(op!=Op::open){
   check(owner->issue(req(1,Op::open,"/emucap_ro/dir/data"),error)&&owner->deliver(delivered(1),result,error),"orphan live reader");
   id=2;
  }
  std::unique_ptr<Session::Work> retained;
  auto request=op==Op::open?req(id,op,"/emucap_ro/dir/data"):req(id,op,{},3,op==Op::read?2:0);
  check(owner->issue(request,error)&&owner->prepare(delivered(id),retained,error),"orphan prepared operation");
  owner.reset();
  const auto previous=calls;watching=true;
  const bool executed=retained->execute(error);
  watching=false;
  check(!executed,"destroyed Session revokes prepared backend work");
  check(calls.open==previous.open&&calls.read==previous.read&&calls.close==previous.close&&calls.metadata==previous.metadata,"orphan work performs zero real OS calls");
 };
 orphan(Op::open,false);orphan(Op::read,false);orphan(Op::close,false);orphan(Op::open,true);
 // Explicit POSIX-compatible restricted path/error semantics.
 auto run=[&](Request r){check(replay->issue(r,error)&&replay->deliver(delivered(r.id),result,error),"error delivery");};
 run(req(6,Op::open,"/emucap_ro/dir/data/"));check(result.error==ENOTDIR,"regular file plus trailing slash");
 run(req(7,Op::open,"/emucap_ro/empty"));check(result.error==EISDIR,"directory open");
 run(req(8,Op::open,"/emucap_ro/dir/data/child"));check(result.error==ENOTDIR,"file ancestor traversal");
 run(req(9,Op::open,"/emucap_ro/missing"));check(result.error==ENOENT,"missing canonical path");
 run(req(10,Op::read,{},50,1));check(result.error==EBADF,"unknown logical fd");
 auto write=req(11,Op::open,"/emucap_ro/dir/data");write.flags=1;run(write);check(result.error==EROFS,"write flags never open backend");
 check(!replay->issue(req(12,Op::open,"/emucap_ro/../escape"),error),"unsafe path before event");
 auto wrong=tape;wrong.base[0]^=1;std::unique_ptr<Session> bad;
 check(!Session::replay(base,wrong,bad,error)&&!bad,"base mismatch before session publication");
 auto corrupt=tape;corrupt.entries[1].result.bytes.resize(3);
 check(!Session::replay(base,corrupt,bad,error)&&!bad,"impossible partial read rejected on admission");
 const auto child=::fork();check(child>=0,"session fork");
 if(child==0){
  std::shared_ptr<Base> own;std::unique_ptr<Session> first;std::unique_ptr<Handoff> transfer;Tape saved;std::vector<uint8_t> encoded;Result response;
  if(!Base::capture(root/"base",own,error)||!Session::record(own,first,error)||
     !first->issue(req(1,Op::open,"/emucap_ro/dir/data"),error)||!first->deliver(delivered(1),response,error)||
     !first->issue(req(2,Op::read,{},3,2),error)||!first->deliver(delivered(2),response,error)||
     !first->snapshot(saved,error)||!encode_tape(saved,encoded,error)||!own->handoff(transfer,error)||!transfer->arm(error))::_exit(20);
  std::string hex;const char* digits="0123456789abcdef";for(auto b:encoded){hex+=digits[b>>4];hex+=digits[b&15];}
  if(::setenv("EMUCAP_RPCS3_VFS_TAPE_TEST",hex.c_str(),1))::_exit(21);
  fs::remove_all(root/"base");
  ::execl("/proc/self/exe","session-test","adopt-session",static_cast<char*>(nullptr));::_exit(22);
 }
 int status=0;check(::waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==43,"actual exec wire+retained base prefix and continuation without original source");
 std::cout<<"VFS session checks="<<checks<<" PASS\n";return 0;
 }catch(const std::exception& e){watching=false;std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
}
