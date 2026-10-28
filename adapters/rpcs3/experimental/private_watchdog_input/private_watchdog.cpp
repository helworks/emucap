// SPDX-License-Identifier: GPL-2.0-or-later
#include "private_watchdog.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
namespace emucap_rpcs3::private_watchdog {
namespace {
std::string env(const char* key){const char* value=std::getenv(key);return value?value:"";}
[[noreturn]]void bad(const char* why){std::fprintf(stderr,"[private-watchdog] unsupported before effect: %s\n",why);std::abort();}
struct Selection {std::string mode,generation;bool selected=false;};
const Selection& selection(){static const auto* value=new Selection([] {
  Selection s;s.mode=env("EMUCAP_RPCS3_PRIVATE_WATCHDOG");
  if(!s.mode.empty()&&s.mode!="normal"&&s.mode!=policy_v1)bad("unknown watchdog policy");
  s.selected=s.mode==policy_v1;s.generation=env("EMUCAP_GENERATION_HOME");return s;
}());return *value;}
}
bool guest_unavailable_v1() noexcept {
  const auto& s=selection();
  if(env("EMUCAP_RPCS3_PRIVATE_WATCHDOG")!=s.mode)bad("watchdog mode changed after process selection");
  return s.selected;
}
bool current_policy_v1(PolicyV1& output,std::string& error) {
  const auto& s=selection();
  if(!guest_unavailable_v1()){output={};error.clear();return true;}
  if(s.generation.empty()||env("EMUCAP_GENERATION_HOME")!=s.generation){error="watchdog generation missing/changed";return false;}
  std::error_code ec;const std::filesystem::path root(s.generation);
  if(!root.is_absolute()||root.lexically_normal()!=root){error="watchdog generation must be canonical absolute";return false;}
  for(auto p=root;!p.empty()&&p!=p.root_path();p=p.parent_path()) {
    if(std::filesystem::is_symlink(p,ec)||ec){error="watchdog generation alias/unavailable";return false;}
  }
  const auto path=root/"watchdog-policy.bundle";
  const int fd=::open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC);
  if(fd<0){error="watchdog policy bundle unavailable";return false;}
  struct stat status{};std::string text;char buffer[512];bool ok=::fstat(fd,&status)==0&&S_ISREG(status.st_mode)&&status.st_nlink==1&&status.st_size>0&&status.st_size<=4096;
  if(ok)for(;;){const auto n=::read(fd,buffer,sizeof(buffer));if(n<0){ok=false;break;}if(!n)break;text.append(buffer,static_cast<std::size_t>(n));if(text.size()>4096){ok=false;break;}}
  ::close(fd);
  const std::string expected=std::string(runtime_abi_v1)+"\n"+policy_v1+"\n"+pin_v1+"\n"+s.generation+"\n";
  if(!ok||text!=expected){error="watchdog bundle ABI/pin/policy/generation mismatch";return false;}
  output={1,s.generation,text};error.clear();return true;
}
PolicyV1 require_policy_v1(){PolicyV1 value;std::string error;if(!current_policy_v1(value,error))bad(error.c_str());return value;}
extern "C" [[gnu::used,gnu::retain]]const char* emucap_private_watchdog_abi_v1(){return runtime_abi_v1;}
}
