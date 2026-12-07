// Linux-only, internal read-only VFS base. No Native admission is inferred here.
#pragma once
#include "emucap_rpcs3_replay_identity.h"
#include <climits>
#include <cstdio>
#include <linux/memfd.h>
#include <sys/syscall.h>
#include <set>
#include <memory>
#include <optional>
#include <mutex>
#include <thread>

namespace emucap_rpcs3::vfs {
namespace fs=std::filesystem;
using Digest=emucap_rpcs3_replay::identity::Digest;
using Hash=emucap_rpcs3_replay::identity::Hash;
inline constexpr size_t kMaxBytes=1u<<20,kMaxFiles=64,kMaxDirs=64,kMaxRelative=128,kMaxGuestPath=1024,kMaxHandoffHex=65536;
inline constexpr int kSeals=F_SEAL_SEAL|F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_WRITE;
inline void field(Hash& h,std::string_view s){emucap_front_auth::detail::AppendField(h,s);}
inline bool reject(std::string& e,const char* why){e=why;return false;}
inline bool nonzero(const Digest& d){return std::any_of(d.begin(),d.end(),[](uint8_t x){return x!=0;});}
struct Canonical {std::string relative;bool directory=false;};
inline bool canonical_path(const std::string& path,Canonical& out,std::string& error) {
 if(path.empty()||path.size()>kMaxGuestPath||path[0]!='/'||path.find(char(0))!=std::string::npos||path.find('\\')!=std::string::npos)
  return reject(error,"invalid VFS guest path");
 std::vector<std::string> parts;size_t at=0;std::string last;
 while(at<path.size()){
  const auto end=path.find('/',at);const auto part=path.substr(at,end==std::string::npos?end:end-at);
  if(!part.empty()){last=part;if(part=="..")return reject(error,"VFS parent traversal rejected");if(part!=".")parts.push_back(part);}
  if(end==std::string::npos)break;
  at=end+1;
 }
 if(parts.empty()||parts[0]!="emucap_ro")return reject(error,"path is outside the internal VFS namespace");
 Canonical result;result.directory=path.back()=='/'||last==".";
 for(size_t i=1;i<parts.size();++i){if(i>1)result.relative+='/';result.relative+=parts[i];}
 if(result.relative.size()>kMaxRelative)return reject(error,"VFS relative path exceeds profile bound");
 out=std::move(result);error.clear();return true;
}
inline bool relative_name(const std::string& name){
 Canonical p;std::string error;
 return !name.empty()&&canonical_path("/emucap_ro/"+name,p,error)&&p.relative==name&&!p.directory;
}
// Reject excess metadata while walking instead of allocating an unbounded tree.
inline std::vector<std::pair<std::string,bool>> bounded_inventory(const fs::path& root) {
 std::vector<std::pair<std::string,bool>> entries;size_t files=0,dirs=0;
 for(const auto& entry:fs::recursive_directory_iterator(root)){
  const auto status=entry.symlink_status();const bool directory=fs::is_directory(status);
  if(!directory&&!fs::is_regular_file(status))throw std::runtime_error("VFS source links/special entries rejected");
  const auto name=entry.path().lexically_relative(root).generic_string();
  if(!relative_name(name))throw std::runtime_error("VFS source relative name outside bound");
  if(directory?++dirs>kMaxDirs:++files>kMaxFiles)throw std::runtime_error("VFS inventory entry bound exceeded");
  entries.emplace_back(name,directory);
 }
 std::sort(entries.begin(),entries.end());return entries;
}
struct Binding {std::string name;int fd=-1;uint64_t device=0,inode=0,size=0;Digest digest{};};
inline bool actual(const Binding& b,std::string& error) {
 struct stat info{};
 if(b.fd<3||::fstat(b.fd,&info)||!S_ISREG(info.st_mode)||static_cast<uint64_t>(info.st_dev)!=b.device||
    static_cast<uint64_t>(info.st_ino)!=b.inode||static_cast<uint64_t>(info.st_size)!=b.size)
  return reject(error,"VFS retained descriptor was closed/replaced/resized");
 const int seals=::fcntl(b.fd,F_GET_SEALS);
 if(seals<0||(seals&kSeals)!=kSeals)return reject(error,"VFS retained descriptor lacks actual immutable seals");
 error.clear();return true;
}
inline bool hash_fd(int fd,uint64_t size,Digest& digest,std::string& error) {
 if(size>kMaxBytes)return reject(error,"VFS descriptor exceeds base byte bound");
 Hash hash;std::array<uint8_t,65536> bytes{};uint64_t at=0;
 while(at<size){
  const size_t want=static_cast<size_t>(std::min<uint64_t>(bytes.size(),size-at));
  const auto got=::pread(fd,bytes.data(),want,static_cast<off_t>(at));
  if(got<0&&errno==EINTR)continue;
  if(got<=0)return reject(error,"VFS retained descriptor read failed/truncated");
  hash.Update(bytes.data(),static_cast<size_t>(got));at+=static_cast<uint64_t>(got);
 }
 digest=hash.Finish();error.clear();return true;
}
inline int source_open(int root,const std::string& relative) {
 int directory=::fcntl(root,F_DUPFD_CLOEXEC,3);
 if(directory<0)return -1;
 size_t at=0;
 for(;;){
  const auto slash=relative.find('/',at);
  const auto name=relative.substr(at,slash==std::string::npos?slash:slash-at);
  const int flags=O_RDONLY|O_CLOEXEC|O_NOFOLLOW|(slash==std::string::npos?0:O_DIRECTORY);
  const int next=::openat(directory,name.c_str(),flags);
  ::close(directory);
  if(next<0||slash==std::string::npos)return next;
  directory=next;at=slash+1;
 }
}
inline void owned_close(const Binding& b,pid_t owner) noexcept {
 if(b.fd<0||owner!=::getpid())return;
 struct stat info{};
 if(!::fstat(b.fd,&info)&&static_cast<uint64_t>(info.st_dev)==b.device&&static_cast<uint64_t>(info.st_ino)==b.inode)
  if(::close(b.fd))std::fprintf(stderr,"[emucap-vfs] owned descriptor close failed\n");
}
class Handoff;
class Base:public std::enable_shared_from_this<Base> {
 friend class Handoff;
 std::vector<Binding> files_;
 std::set<std::string> directories_;
 Digest identity_{};
 pid_t owner_=::getpid();
 static Digest fingerprint(const std::vector<Binding>& files,const std::set<std::string>& dirs) {
  Hash hash;field(hash,"RPC-VFS-sealed-base-v1");
  for(const auto& dir:dirs){field(hash,"directory");field(hash,dir);}
  for(const auto& file:files){field(hash,"file");field(hash,file.name);hash.Update(file.digest.data(),file.digest.size());}
  return hash.Finish();
 }
 static bool shape(const std::vector<Binding>& files,const std::set<std::string>& dirs,std::string& error) {
  if(files.empty()||files.size()>kMaxFiles||dirs.size()>kMaxDirs)return reject(error,"VFS base entry-count bound exceeded/empty");
  uint64_t total=0;std::set<std::string> names;
  for(const auto& dir:dirs){
   if(!relative_name(dir))return reject(error,"VFS invalid canonical directory name");
   for(auto slash=dir.find('/');slash!=std::string::npos;slash=dir.find('/',slash+1))
    if(!dirs.count(dir.substr(0,slash)))return reject(error,"VFS directory lacks admitted ancestry");
  }
  for(const auto& file:files){
   if(!relative_name(file.name)||!nonzero(file.digest)||!names.insert(file.name).second||dirs.count(file.name))
    return reject(error,"VFS invalid/duplicate file identity");
   if(file.size>kMaxBytes-total)return reject(error,"VFS base byte bound exceeded");
   total+=file.size;
   for(auto slash=file.name.find('/');slash!=std::string::npos;slash=file.name.find('/',slash+1))
    if(!dirs.count(file.name.substr(0,slash)))return reject(error,"VFS file lacks admitted directory ancestry");
  }
  return true;
 }
 std::string wire()const {
  using emucap_rpcs3_replay::detail::put;
  std::vector<uint8_t> bytes{'R','P','C','V','F','D','1',0};
  put(bytes,static_cast<uint64_t>(owner_),8);put(bytes,directories_.size(),2);put(bytes,files_.size(),2);
  bytes.insert(bytes.end(),identity_.begin(),identity_.end());
  for(const auto& dir:directories_){put(bytes,dir.size(),2);bytes.insert(bytes.end(),dir.begin(),dir.end());}
  for(const auto& file:files_){
   put(bytes,file.name.size(),2);bytes.insert(bytes.end(),file.name.begin(),file.name.end());
   put(bytes,static_cast<uint64_t>(file.fd),4);put(bytes,file.device,8);put(bytes,file.inode,8);put(bytes,file.size,8);
   bytes.insert(bytes.end(),file.digest.begin(),file.digest.end());
  }
  static constexpr char digits[]="0123456789abcdef";std::string hex;hex.reserve(bytes.size()*2);
  for(uint8_t byte:bytes){hex+=digits[byte>>4];hex+=digits[byte&15];}
  return hex;
 }
public:
 ~Base(){for(const auto& file:files_)owned_close(file,owner_);}
 Base(const Base&)=delete;Base& operator=(const Base&)=delete;
 Base()=default;
 const Digest& identity()const{return identity_;}
 const std::set<std::string>& directories()const{return directories_;}
 std::vector<Binding> bindings()const{return files_;} // metadata, never adoption authority.
 bool validate(std::string& error)const {
  if(owner_!=::getpid())return reject(error,"VFS base belongs to another process; actual adoption required");
  for(const auto& file:files_)if(!actual(file,error))return false;
  error.clear();return true;
 }
 int open_reader(const std::string& name,std::string& error)const {
  if(!validate(error))return -1;
  const auto found=std::find_if(files_.begin(),files_.end(),[&](const auto& f){return f.name==name;});
  if(found==files_.end()){error="VFS file not admitted";return -1;}
  const auto path="/proc/self/fd/"+std::to_string(found->fd);
  const int fd=::open(path.c_str(),O_RDONLY|O_CLOEXEC);
  if(fd<0)error="VFS immutable reader open failed";else error.clear();
  return fd;
 }
 bool handoff(std::unique_ptr<Handoff>&,std::string&);
 static bool capture(const fs::path& source,std::shared_ptr<Base>& out,std::string& error) {
  if(out)return reject(error,"VFS base holder is already published");
  const int root=::open(source.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
  if(root<0)return reject(error,"VFS base root open failed/symlink");
  struct Close {int fd;~Close(){::close(fd);}} root_close{root};
  try {
   const fs::path anchored="/proc/self/fd/"+std::to_string(root);
   const auto entries=bounded_inventory(anchored);
   std::vector<std::pair<std::string,std::vector<uint8_t>>> captured;std::set<std::string> dirs;
   uint64_t total=0;
   for(const auto& entry:entries){
    if(!relative_name(entry.first))return reject(error,"VFS source relative path invalid/too long");
    if(entry.second){dirs.insert(entry.first);if(dirs.size()>kMaxDirs)return reject(error,"VFS directory bound exceeded");continue;}
    if(captured.size()==kMaxFiles)return reject(error,"VFS file-count bound exceeded");
    const int fd=source_open(root,entry.first);if(fd<0)return reject(error,"VFS source open failed/link");
    Close input{fd};struct stat before{},after{};
    if(::fstat(fd,&before)||!S_ISREG(before.st_mode)||before.st_size<0||
       static_cast<uint64_t>(before.st_size)>kMaxBytes-total)return reject(error,"VFS source byte bound/type rejected");
    std::vector<uint8_t> bytes(static_cast<size_t>(before.st_size));size_t at=0;
    while(at<bytes.size()){
     const auto n=::read(fd,bytes.data()+at,bytes.size()-at);
     if(n<0&&errno==EINTR)continue;
     if(n<=0)return reject(error,"VFS source read failed/truncated");
     at+=static_cast<size_t>(n);
    }
    if(::fstat(fd,&after)||before.st_dev!=after.st_dev||before.st_ino!=after.st_ino||before.st_size!=after.st_size||
       before.st_mtim.tv_sec!=after.st_mtim.tv_sec||before.st_mtim.tv_nsec!=after.st_mtim.tv_nsec||
       before.st_ctim.tv_sec!=after.st_ctim.tv_sec||before.st_ctim.tv_nsec!=after.st_ctim.tv_nsec)
     return reject(error,"VFS source changed during materialization");
    total+=bytes.size();captured.emplace_back(entry.first,std::move(bytes));
   }
   if(bounded_inventory(anchored)!=entries)return reject(error,"VFS source inventory changed");
   auto base=std::make_shared<Base>();base->directories_=std::move(dirs);
   for(const auto& item:captured){
    const int fd=static_cast<int>(::syscall(SYS_memfd_create,"emucap-vfs-base",MFD_CLOEXEC|MFD_ALLOW_SEALING));
    if(fd<0)return reject(error,"VFS memfd materialization unavailable");
    struct stat info{};if(::fstat(fd,&info)){::close(fd);return reject(error,"VFS memfd fstat failed");}
    Binding file{item.first,fd,static_cast<uint64_t>(info.st_dev),static_cast<uint64_t>(info.st_ino),item.second.size(),{}};
    base->files_.push_back(file);size_t at=0;
    while(at<item.second.size()){
     const auto n=::write(fd,item.second.data()+at,item.second.size()-at);
     if(n<0&&errno==EINTR)continue;
     if(n<=0)return reject(error,"VFS memfd write failed");
     at+=static_cast<size_t>(n);
    }
    if(::fcntl(fd,F_ADD_SEALS,kSeals)<0)return reject(error,"VFS actual immutable seals failed");
    if(!hash_fd(fd,file.size,base->files_.back().digest,error))return false;
   }
   if(!shape(base->files_,base->directories_,error)||!base->validate(error))return false;
   base->identity_=fingerprint(base->files_,base->directories_);
   out=std::move(base);error.clear();return true;
  }catch(const std::exception& e){error=e.what();return false;}
 }
 static bool inherit(const char* encoded,std::shared_ptr<Base>& out,std::string& error) {
  using emucap_rpcs3_replay::detail::get;
  if(out||!encoded)return reject(error,"VFS inherited holder occupied/manifest absent");
  const std::string hex(encoded);
  if(hex.empty()||hex.size()>kMaxHandoffHex||hex.size()%2)return reject(error,"VFS inherited manifest size invalid");
  auto nibble=[](char x)->int{return x>='0'&&x<='9'?x-'0':x>='a'&&x<='f'?x-'a'+10:-1;};
  std::vector<uint8_t> bytes;bytes.reserve(hex.size()/2);
  for(size_t i=0;i<hex.size();i+=2){int a=nibble(hex[i]),b=nibble(hex[i+1]);if(a<0||b<0)return reject(error,"VFS inherited manifest hex invalid");bytes.push_back(static_cast<uint8_t>(a*16+b));}
  const uint8_t magic[8]={'R','P','C','V','F','D','1',0};
  if(bytes.size()<52||std::memcmp(bytes.data(),magic,8))return reject(error,"VFS inherited manifest version invalid");
  size_t at=8;uint64_t pid=0,nd=0,nf=0;
  if(!get(bytes,at,pid,8)||pid!=static_cast<uint64_t>(::getpid())||!get(bytes,at,nd,2)||nd>kMaxDirs||
     !get(bytes,at,nf,2)||nf==0||nf>kMaxFiles)return reject(error,"VFS inherited manifest process/count invalid");
  Digest expected{};std::copy_n(bytes.begin()+at,32,expected.begin());at+=32;
  if(!nonzero(expected))return reject(error,"VFS inherited base identity missing");
  auto name=[&](std::string& value){uint64_t length=0;if(!get(bytes,at,length,2)||length>kMaxRelative||length>bytes.size()-at)return false;value.assign(bytes.begin()+at,bytes.begin()+at+length);at+=static_cast<size_t>(length);return relative_name(value);};
  std::set<std::string> dirs;std::vector<Binding> bindings;std::set<int> seen;
  for(uint64_t i=0;i<nd;++i){std::string dir;if(!name(dir)||!dirs.insert(dir).second)return reject(error,"VFS inherited directory invalid");}
  for(uint64_t i=0;i<nf;++i){
   Binding file;uint64_t fd=0;
   if(!name(file.name)||!get(bytes,at,fd,4)||fd<3||fd>INT_MAX||!seen.insert(static_cast<int>(fd)).second||
      !get(bytes,at,file.device,8)||!get(bytes,at,file.inode,8)||!get(bytes,at,file.size,8)||bytes.size()-at<32)
    return reject(error,"VFS inherited binding malformed");
   file.fd=static_cast<int>(fd);std::copy_n(bytes.begin()+at,32,file.digest.begin());at+=32;bindings.push_back(file);
  }
  if(at!=bytes.size()||!std::is_sorted(bindings.begin(),bindings.end(),[](const auto& a,const auto& b){return a.name<b.name;})||
     !shape(bindings,dirs,error))return reject(error,"VFS inherited inventory invalid/noncanonical");
  for(const auto& file:bindings){
   Digest digest{};
   if(!actual(file,error)||!hash_fd(file.fd,file.size,digest,error)||digest!=file.digest)return reject(error,"VFS inherited actual descriptor identity mismatch");
   const int flags=::fcntl(file.fd,F_GETFD);
   if(flags<0||(flags&FD_CLOEXEC))return reject(error,"VFS descriptor was not retained across controlled exec");
  }
  if(fingerprint(bindings,dirs)!=expected)return reject(error,"VFS inherited base fingerprint mismatch");
  auto base=std::make_shared<Base>();base->directories_=dirs;base->identity_=expected;
  for(const auto& file:bindings){auto pending=file;pending.fd=-1;base->files_.push_back(std::move(pending));}
  size_t changed=0;
  for(const auto& file:bindings){
   if(::fcntl(file.fd,F_SETFD,FD_CLOEXEC)<0){
    for(size_t i=0;i<changed;++i)(void)::fcntl(bindings[i].fd,F_SETFD,0);
    return reject(error,"VFS inherited descriptor CLOEXEC restore failed");
   }
   ++changed;
  }
  for(const auto& file:bindings)if(!actual(file,error)){for(const auto& old:bindings)(void)::fcntl(old.fd,F_SETFD,0);return false;}
  for(size_t i=0;i<bindings.size();++i)base->files_[i].fd=bindings[i].fd;
  out=std::move(base);error.clear();return true;
 }
};
// The handoff environment is process-global; different Bases share this gate.
// It is never a Native lock and arm never waits for a contended transaction.
inline std::mutex& handoff_gate(){static auto* value=new std::mutex;return *value;}
class Handoff {
 inline static thread_local const Handoff* active_=nullptr; // Reentry rejection before std::mutex::try_lock.
 std::unique_lock<std::mutex> transaction_;std::thread::id thread_=std::this_thread::get_id();
 std::shared_ptr<Base> base_;std::string wire_;std::optional<std::string> previous_;std::vector<int> flags_;bool armed_=false;pid_t owner_=::getpid();
public:
 explicit Handoff(std::shared_ptr<Base> base):base_(std::move(base)),wire_(base_->wire()){}
 ~Handoff(){
  if(owner_!=::getpid()){(void)transaction_.release();return;} // Child must never unlock/restore the parent's handoff.
  if(thread_!=std::this_thread::get_id())std::terminate();
  if(armed_){std::string error;if(!rollback(error))std::fprintf(stderr,"[emucap-vfs] handoff rollback failed: %s\n",error.c_str());}
 }
 bool arm(std::string& error){
  if(owner_!=::getpid()||thread_!=std::this_thread::get_id())return reject(error,"VFS handoff belongs to another process/thread");
  if(active_||armed_||wire_.size()>kMaxHandoffHex)return reject(error,"VFS handoff unavailable/reentrant/invalid");
  std::unique_lock<std::mutex> transaction(handoff_gate(),std::try_to_lock);
  if(!transaction.owns_lock())return reject(error,"VFS process handoff already has an actual owner");
  if(!base_->validate(error))return false;
  const char* old=std::getenv("EMUCAP_RPCS3_VFS_HANDOFF");previous_=old?std::optional<std::string>(old):std::nullopt;
  flags_.clear();
  for(const auto& file:base_->files_){const int flags=::fcntl(file.fd,F_GETFD);if(flags<0)return reject(error,"VFS handoff descriptor flags unavailable");flags_.push_back(flags);}
  transaction_=std::move(transaction);armed_=true;active_=this;
  for(size_t i=0;i<base_->files_.size();++i)if(::fcntl(base_->files_[i].fd,F_SETFD,flags_[i]&~FD_CLOEXEC)<0){std::string ignored;(void)rollback(ignored);return reject(error,"VFS handoff inheritance failed");}
  if(::setenv("EMUCAP_RPCS3_VFS_HANDOFF",wire_.c_str(),1)){std::string ignored;(void)rollback(ignored);return reject(error,"VFS handoff environment failed");}
  error.clear();return true;
 }
 bool rollback(std::string& error){
  if(owner_!=::getpid()||thread_!=std::this_thread::get_id())return reject(error,"VFS handoff rollback belongs to another process/thread");
  if(!armed_){error.clear();return true;}
  if(active_!=this||!transaction_.owns_lock())return reject(error,"VFS handoff rollback lacks actual transaction");
  bool ok=true;
  for(size_t i=0;i<base_->files_.size();++i){std::string actual_error;if(!actual(base_->files_[i],actual_error)||::fcntl(base_->files_[i].fd,F_SETFD,flags_[i])<0)ok=false;}
  const int result=previous_?::setenv("EMUCAP_RPCS3_VFS_HANDOFF",previous_->c_str(),1) : ::unsetenv("EMUCAP_RPCS3_VFS_HANDOFF");
  armed_=false;active_=nullptr;transaction_.unlock();
  if(!ok||result)return reject(error,"VFS handoff actual resource/environment rollback failed");
  error.clear();return true;
 }
};
inline bool Base::handoff(std::unique_ptr<Handoff>& out,std::string& error){
 if(out||!validate(error))return reject(error,"VFS handoff holder occupied or base invalid");
 out=std::make_unique<Handoff>(shared_from_this());error.clear();return true;
}
} // namespace emucap_rpcs3::vfs
