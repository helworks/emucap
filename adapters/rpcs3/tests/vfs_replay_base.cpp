#include <filesystem>
#include <fstream>
#include <iostream>
#include <atomic>
#include <sys/wait.h>
#include "emucap_rpcs3_vfs_base.h"
namespace fs=std::filesystem;
using namespace emucap_rpcs3::vfs;
unsigned checks=0;
void check(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
void put(const fs::path& p,const std::string& data){fs::create_directories(p.parent_path());std::ofstream f(p,std::ios::binary);f<<data;if(!f)throw std::runtime_error("fixture write");}
int main(int argc,char** argv){
 try{
 std::string error;
 if(argc==2&&std::string(argv[1])=="adopt") {
   std::shared_ptr<Base> base;
   check(Base::inherit(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"),base,error),error.c_str());
   check(base->validate(error),"inherited descriptors retain actual seals/lifetimes");
   const int fd=base->open_reader("dir/data",error);check(fd>=0,"adopted base opens real reader without host source");
   char bytes[8]{};check(::read(fd,bytes,8)==5&&std::string(bytes,5)=="hello","actual inherited memfd bytes");
   ::close(fd);std::cout<<"VFS base exec checks="<<checks<<" PASS"<<std::endl;return 42;
 }
 check(argc==2,"fixture directory required");const fs::path root=argv[1];
 put(root/"source/dir/data","hello");fs::create_directories(root/"source/empty");
 std::shared_ptr<Base> base;check(Base::capture(root/"source",base,error),error.c_str());check(base->validate(error),"sealed base valid");
 Canonical canonical;check(canonical_path("/emucap_ro//dir/./data",canonical,error)&&canonical.relative=="dir/data","dot/slashes canonical");
 for(const auto& path:std::vector<std::string>{"/emucap_ro/../escape","/outside/data",std::string("/emucap_ro/a")+char(0)+"b","/emucap_ro/"+std::string(300,'x')})
   check(!canonical_path(path,canonical,error),"invalid path rejects");
 std::unique_ptr<Handoff> handoff;check(base->handoff(handoff,error),"real descriptor handoff prepared");
 check(handoff->arm(error),"handoff inheritance armed");
 auto metadata=base->bindings();check(!metadata.empty(),"actual bindings available for protocol");
 check((::fcntl(metadata[0].fd,F_GETFD)&FD_CLOEXEC)==0,"only controlled handoff makes FD inheritable");
 check(handoff->rollback(error),"handoff flags/env rollback");
 check(::fcntl(metadata[0].fd,F_GETFD)&FD_CLOEXEC,"rollback restores CLOEXEC");
 ::setenv("EMUCAP_RPCS3_VFS_HANDOFF","previous",1);
 check(handoff->arm(error)&&handoff->rollback(error)&&std::string(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"))=="previous","first environment rollback preserves previous value");
 ::unsetenv("EMUCAP_RPCS3_VFS_HANDOFF");
 check(handoff->arm(error)&&handoff->rollback(error)&&!std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"),"next rollback preserves current absence, not stale prior environment");
 {
   std::unique_ptr<Handoff> first,second;std::shared_ptr<Base> other;std::unique_ptr<Handoff> third;
   check(base->handoff(first,error)&&base->handoff(second,error)&&Base::capture(root/"source",other,error)&&other->handoff(third,error),"overlapping handoff fixtures");
   ::setenv("EMUCAP_RPCS3_VFS_HANDOFF","prior-global",1);
   check(first->arm(error),"first global handoff armed");
   const std::string active=std::getenv("EMUCAP_RPCS3_VFS_HANDOFF");
   check(!second->arm(error)&&std::string(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"))==active,"same Base overlapping handoff rejected before env mutation");
   check(!third->arm(error)&&std::string(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"))==active,"different Base overlapping handoff rejected globally");
   bool foreign_rejected=false;
   std::thread foreign_thread([&]{
    std::string why;std::unique_ptr<Handoff> foreign;
    foreign_rejected=!first->rollback(why)&&!first->arm(why)&&other->handoff(foreign,why)&&!foreign->arm(why);
   });foreign_thread.join();
   check(foreign_rejected,"foreign thread cannot release active handoff or arm a competing Base");
   check(first->rollback(error)&&std::string(std::getenv("EMUCAP_RPCS3_VFS_HANDOFF"))=="prior-global","single global transaction restores previous environment");
   check((::fcntl(metadata[0].fd,F_GETFD)&FD_CLOEXEC)!=0,"rejected overlap cannot leave descriptor inheritable");
   check(second->arm(error)&&second->rollback(error),"next transaction acquires actual released ownership");
   std::atomic<bool> running{true},foreign_ok{true};
   std::thread racing([&]{while(running.load()){std::string why;if(first->arm(why)||first->rollback(why))foreign_ok.store(false);}});
   bool owner_ok=true;for(unsigned i=0;i<100;++i)if(!first->arm(error)||!first->rollback(error))owner_ok=false;
   running.store(false);racing.join();
   check(owner_ok&&foreign_ok.load(),"foreign rejection races actual owner arm/rollback without reading mutable transaction state");
   ::unsetenv("EMUCAP_RPCS3_VFS_HANDOFF");
 }
 {
   std::shared_ptr<Base> damaged;check(Base::capture(root/"source",damaged,error),"closed FD fixture");
   const int fd=damaged->bindings()[0].fd;::close(fd);
   check(!damaged->validate(error),"closed retained FD rejects");
 }
 {
   put(root/"foreign","foreign");
   std::shared_ptr<Base> damaged;check(Base::capture(root/"source",damaged,error),"replaced FD fixture");
   const int target=damaged->bindings()[0].fd;const int foreign=::open((root/"foreign").c_str(),O_RDONLY|O_CLOEXEC);
   check(foreign>=0&&::dup2(foreign,target)==target,"actual FD replacement");::close(foreign);
   check(!damaged->validate(error),"replaced actual FD identity rejects");
   damaged.reset();check(::fcntl(target,F_GETFD)>=0,"destructor never closes foreign replacement");::close(target);
 }
 {
   check(handoff->arm(error),"adoption-negative handoff armed");
   const std::string wire=std::getenv("EMUCAP_RPCS3_VFS_HANDOFF");
   auto unhex=[](const std::string& s){std::vector<uint8_t> b;for(size_t i=0;i<s.size();i+=2)b.push_back(static_cast<uint8_t>(std::stoul(s.substr(i,2),nullptr,16)));return b;};
   auto bytes=unhex(wire);
   auto get=[&](size_t at,size_t width){uint64_t v=0;for(size_t n=0;n<width;++n)v|=uint64_t(bytes[at+n])<<(8*n);return v;};
   size_t at=52;const auto directories=get(16,2);
   for(uint64_t i=0;i<directories;++i)at+=2+get(at,2);
   at+=2+get(at,2); // first descriptor fields follow its canonical name
   const int unsealed=static_cast<int>(::syscall(SYS_memfd_create,"unsealed-negative",MFD_ALLOW_SEALING));
   check(unsealed>=0&&::write(unsealed,"hello",5)==5,"actual unsealed memfd fixture");
   struct stat info{};check(::fstat(unsealed,&info)==0,"unsealed actual stat");
   auto put_wire=[&](size_t where,uint64_t value,size_t width){for(size_t i=0;i<width;++i)bytes[where+i]=static_cast<uint8_t>(value>>(8*i));};
   put_wire(at,static_cast<uint64_t>(unsealed),4);put_wire(at+4,static_cast<uint64_t>(info.st_dev),8);put_wire(at+12,static_cast<uint64_t>(info.st_ino),8);
   static const char* digits="0123456789abcdef";std::string forged;
   for(auto byte:bytes){forged+=digits[byte>>4];forged+=digits[byte&15];}
   std::shared_ptr<Base> rejected;
   check(!Base::inherit(forged.c_str(),rejected,error)&&!rejected,"actual descriptor without seals rejects despite matching bytes/metadata");
   ::close(unsealed);check(handoff->rollback(error),"negative adoption restores original resources");
 }
 {
   std::shared_ptr<Base> damaged;std::unique_ptr<Handoff> transfer;std::shared_ptr<Base> rejected;
   check(Base::capture(root/"source",damaged,error)&&damaged->handoff(transfer,error)&&transfer->arm(error),"closed adoption fixture");
   const std::string wire=std::getenv("EMUCAP_RPCS3_VFS_HANDOFF");::close(damaged->bindings()[0].fd);
   check(!Base::inherit(wire.c_str(),rejected,error)&&!rejected,"actual closed inherited FD rejects before holder publication");
   check(!transfer->rollback(error),"closed-resource rollback reports failure rather than pretending restored");
 }
 {
   std::shared_ptr<Base> damaged;std::unique_ptr<Handoff> transfer;std::shared_ptr<Base> rejected;
   check(Base::capture(root/"source",damaged,error)&&damaged->handoff(transfer,error)&&transfer->arm(error),"swapped adoption fixture");
   const std::string wire=std::getenv("EMUCAP_RPCS3_VFS_HANDOFF");const int target=damaged->bindings()[0].fd;
   const int foreign=::open((root/"foreign").c_str(),O_RDONLY);
   check(foreign>=0&&::dup2(foreign,target)==target,"replace inherited descriptor with actual foreign file");::close(foreign);
   check(!Base::inherit(wire.c_str(),rejected,error)&&!rejected,"actual swapped inherited FD rejects without output");
   check(!transfer->rollback(error),"swapped-resource rollback explicitly fails");
   transfer.reset();damaged.reset();check(::fcntl(target,F_GETFD)>=0,"cleanup preserves swapped foreign descriptor");::close(target);
 }
 {
   put(root/"hardlinks/a","same");fs::create_hard_link(root/"hardlinks/a",root/"hardlinks/b");
   put(root/"relocated/b","same");put(root/"relocated/a","same");
   std::shared_ptr<Base> aliases,independent;
   check(Base::capture(root/"hardlinks",aliases,error)&&Base::capture(root/"relocated",independent,error),"hardlink aliases materialize separately");
   auto bindings=aliases->bindings();
   check(bindings.size()==2&&bindings[0].inode!=bindings[1].inode,"admitted hardlink names become distinct sealed objects");
   check(aliases->identity()==independent->identity(),"semantic base hash ignores host root/inode/creation order");
 }
 {
   put(root/"overlarge/data",std::string(kMaxBytes+1,'x'));
   std::shared_ptr<Base> rejected;check(!Base::capture(root/"overlarge",rejected,error)&&!rejected,"byte excess rejects before publication");
   for(unsigned i=0;i<65;++i)put(root/"too-many"/std::to_string(i),"x");
   check(!Base::capture(root/"too-many",rejected,error)&&!rejected,"file-count excess rejects before publication");
   fs::create_directories(root/"links");fs::create_symlink(root/"foreign",root/"links/alias");
   check(!Base::capture(root/"links",rejected,error)&&!rejected,"source symlink never escapes base");
 }
 {
   auto leases=base->bindings();errno=0;
   check(::pwrite(leases[0].fd,"x",1,0)==-1&&errno==EPERM,"actual kernel seals prevent writes");
 }
 // A real child creates its own PID-bound resources then execs, without source reread after exec.
 const auto child=::fork();check(child>=0,"fork");
 if(child==0) {
   std::shared_ptr<Base> own;std::unique_ptr<Handoff> transfer;
   if(!Base::capture(root/"source",own,error)||!own->handoff(transfer,error)||!transfer->arm(error))::_exit(10);
   fs::remove_all(root/"source");
   ::execl("/proc/self/exe","base-test","adopt",static_cast<char*>(nullptr));::_exit(11);
 }
 int status=0;check(::waitpid(child,&status,0)==child&&WIFEXITED(status)&&WEXITSTATUS(status)==42,"sealed base survives actual exec with source removed");
 check(base->validate(error),"child cleanup never closes parent process resources");
 std::cout<<"VFS base checks="<<checks<<" PASS"<<std::endl;return 0;
 }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<std::endl;return 1;}
}
