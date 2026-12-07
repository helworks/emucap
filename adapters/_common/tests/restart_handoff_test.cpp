#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#define private public
#include "emucap_producer.h"
#undef private
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <cstdarg>
#include <stdexcept>
#include <new>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
using namespace emucap_producer;
static constexpr const char* key="EMUCAP_PRODUCER_HANDOFF";
static bool watching=false,install_failure=false,environment_failure=false,flags_failure=false;
static bool inspect_failure=false,prepare_flags_failure=false,allocation_failure=false;
static int allocation_faults=0;
void* operator new(std::size_t size){
 if(allocation_failure){allocation_failure=false;++allocation_faults;throw std::bad_alloc();}
 if(void* memory=std::malloc(size?size:1))return memory;
 throw std::bad_alloc();
}
void operator delete(void* memory)noexcept{std::free(memory);}
void operator delete(void* memory,std::size_t)noexcept{std::free(memory);}
static int watched_fd=-1,sets=0,unsets=0,checks=0,failures=0;
extern "C" int __real_setenv(const char*,const char*,int);
extern "C" int __real_unsetenv(const char*);
extern "C" int __real_fcntl(int,int,...);
extern "C" int __wrap_setenv(const char* name,const char* value,int overwrite){
 if(watching&&!std::strcmp(name,key)){
  ++sets;if((sets==1&&install_failure)||(sets==2&&environment_failure)){errno=ENOMEM;return -1;}
 }
 return __real_setenv(name,value,overwrite);
}
extern "C" int __wrap_unsetenv(const char* name){
 if(watching&&!std::strcmp(name,key)){++unsets;if(environment_failure){errno=ENOMEM;return -1;}}
 return __real_unsetenv(name);
}
extern "C" int __wrap_fcntl(int fd,int cmd,...){
 if(cmd==F_GETFD||cmd==F_GETFL){
  if(watching&&fd==watched_fd&&inspect_failure){errno=EBADF;return -1;}
  return __real_fcntl(fd,cmd);
 }
 va_list args;va_start(args,cmd);const int value=va_arg(args,int);va_end(args);
 if(watching&&fd==watched_fd&&cmd==F_SETFD&&(value&FD_CLOEXEC)&&flags_failure){errno=EIO;return -1;}
 if(watching&&fd==watched_fd&&cmd==F_SETFD&&!(value&FD_CLOEXEC)&&prepare_flags_failure){errno=EIO;return -1;}
 return __real_fcntl(fd,cmd,value);
}
static void check(bool value,const char* why){++checks;if(!value){++failures;std::fprintf(stderr,"FAIL %s\n",why);}}
struct TestBackend:Backend{
 struct LongError:std::exception{const char* what()const noexcept override{return "a deliberately long backend exception message forces allocation while the Common handler copies the original cause";}};
 std::vector<Region> rs;int calls=0,halts=0;bool throw_error=false,unknown_error=false,allocation_error=false;std::string observed;int observed_flags=-1;
 std::string system()const override{return "test";}std::string adapter()const override{return "handoff";}
 std::string build()const override{return "fixture";}std::string content_path()const override{return {};}
 std::vector<Region>& regions()override{return rs;}std::vector<std::string> button_names()const override{return {};}
 void set_buttons(uint64_t)override{}void cpu_state(std::vector<CpuState>&)override{}
 void halt()override{++halts;}
 bool save_state(std::vector<uint8_t>& data,std::string&)override{data={7,8};return true;}
 bool load_state(const std::vector<uint8_t>&,std::string&)override{return false;}
 bool capture(FrameImage&,std::string&)override{return false;}bool restarts_to_load()const override{return true;}
 bool restart_for_load(const std::vector<uint8_t>& data,uint64_t frame,std::string& error)override{
  ++calls;const char* env=std::getenv(key);observed=env?env:"<absent>";observed_flags=__real_fcntl(watched_fd,F_GETFD);
  check(data==std::vector<uint8_t>({7,8})&&frame==23,"actual serialized payload and frame reach backend");
  if(throw_error)throw std::runtime_error("backend exception");
  if(unknown_error)throw 19;
  if(allocation_error){allocation_failure=true;throw LongError{};}
  error="fixture exec failed";return false;
 }
};
static Json parse(const std::string& text){Json result;std::string error;if(!Json::parse(text,result,error))throw std::runtime_error(error);return result;}
static void scenario(const std::string& mode){
 TestBackend backend;Producer producer(backend);producer.frozen_=true;producer.halted_=true;producer.frame_=23;
 int pair[2];if(::socketpair(AF_UNIX,SOCK_STREAM,0,pair))throw std::runtime_error("socketpair");
 watched_fd=pair[0];producer.conn_fd_=pair[0];__real_fcntl(pair[0],F_SETFD,FD_CLOEXEC);
 char path[]="/tmp/emucap-handoff-XXXXXX";int file=::mkstemp(path);if(file<0)throw std::runtime_error("mkstemp");::close(file);
 Json params=Json::object();params.set("path",Json(path));
 auto save=std::make_shared<Producer::Job>();save->id=1;save->method="save_state";save->params=params;
 producer.execute(save);check(parse(save->reply).get("ok").as_bool(),"real Producer saves fixture envelope");
 bool absent=mode=="absent"||mode=="absent-env-error";
 if(absent)__real_unsetenv(key);else __real_setenv(key,mode=="empty"?"":"prior-handoff",1);
 const std::string previous=absent?"":std::getenv(key);
 backend.throw_error=mode=="throw"||mode=="throw-cleanup-error"||mode=="throw-unhalted";
 backend.unknown_error=mode=="unknown"||mode=="unknown-unhalted";
 const bool unhalted=mode=="throw-unhalted"||mode=="unknown-unhalted";
 if(unhalted)producer.halted_=false;
 backend.allocation_error=mode=="exception-allocation";allocation_faults=0;
 inspect_failure=mode=="inspect-error";prepare_flags_failure=mode=="prepare-flags-error";
 install_failure=mode=="install-error";environment_failure=mode=="env-error"||mode=="absent-env-error"||mode=="throw-cleanup-error";
 flags_failure=mode=="flags-error"||mode=="throw-cleanup-error";sets=unsets=0;
 auto load=std::make_shared<Producer::Job>();load->id=2;load->method="load_state";load->params=params;
 watching=true;producer.execute(load);watching=false;
 const Json reply=parse(load->reply);const std::string message=reply.get("error").get("message").as_string();
 check(!reply.get("ok").as_bool(),"failed restart never reports success");
 const bool prepare_failure=install_failure||inspect_failure||prepare_flags_failure;
 check(backend.calls==(prepare_failure?0:1),"failed handoff preparation prevents backend invocation");
 if(!prepare_failure){check((backend.observed_flags&FD_CLOEXEC)==0,"backend receives inheritable actual socket");check(backend.observed.find(std::to_string(pair[0])+",2,23,")==0,"backend receives actual handoff tuple");}
 if(!environment_failure){const char* now=std::getenv(key);check((now!=nullptr)==!absent,"previous environment presence restored");if(now&&!absent)check(now==previous,"previous environment value restored exactly");}
 else check(message.find("handoff environment rollback failed")!=std::string::npos,"environment cleanup failure explicitly reported");
 if(!flags_failure)check(__real_fcntl(pair[0],F_GETFD)==FD_CLOEXEC,"socket descriptor flags restored");
 else check(message.find("Control descriptor rollback failed")!=std::string::npos,"descriptor cleanup failure explicitly reported");
 if(install_failure)check(message.find("handoff environment")!=std::string::npos,"installation failure has specific cause");
 if(backend.throw_error)check(message.find("backend exception")!=std::string::npos,"backend exception cause preserved");
 if(backend.unknown_error)check(reply.get("error").get("kind").as_string()=="internal_error","unknown exception retains prior public error kind");
 if(backend.allocation_error)check(allocation_faults==1,"exception formatting exercised actual allocation failure and RAII unwinding");
 check(producer.frame_.load()==23&&producer.frozen_.load()==!unhalted,"failed handoff preserves prior acknowledged-stop semantics");
 check(backend.halts==0,"backend exception does not manufacture an extra halt acknowledgement");
 __real_unsetenv(key);producer.conn_fd_=-1;::close(pair[0]);::close(pair[1]);::unlink(path);watched_fd=-1;
 std::printf("mode=%s cumulative_checks=%d failures=%d\n",mode.c_str(),checks,failures);
}
int main(){for(const char* mode:{"existing","absent","empty","install-error","throw","unknown","env-error","absent-env-error","flags-error","throw-cleanup-error","inspect-error","prepare-flags-error","exception-allocation","throw-unhalted","unknown-unhalted"})scenario(mode);
 std::printf("restart handoff: %d checks, %d failures\n",checks,failures);return failures?1:0;}
