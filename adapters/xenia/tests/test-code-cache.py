"""Execute actual prepared cache placement/commit bodies against guarded fake pages."""
import os
from pathlib import Path
import subprocess,tempfile,resource
resource.setrlimit(resource.RLIMIT_CORE,(0,0))
here=Path(__file__).resolve().parent
src=here.parent/'work/xenia-canary/src/xenia/cpu/backend/code_cache_base.h'
s=src.read_text()
def body(signature):
 start=s.index(signature)+len(signature);i=start;depth=1
 while depth:
  if s[i]=='{':depth+=1
  elif s[i]=='}':depth-=1
  i+=1
 return s[start:i-1]
code=body('                      void*& code_write_address_out) {')
data=body('  uint32_t PlaceData(const void* data, size_t length) {')
commit=body('  void EnsureCommitted(size_t high_mark) {')
# The signature occurs first in PlaceGuestCode, not the forwarding PlaceHostCode.
start=s.index('  void PlaceGuestCode(')
tail=s[start:];j=tail.index('                      void*& code_write_address_out) {')+len('                      void*& code_write_address_out) {');i=j;depth=1
while depth:
 if tail[i]=='{':depth+=1
 elif tail[i]=='}':depth-=1
 i+=1
code=tail[j:i-1]
header=here.parent/'host/emucap_xenia_code_cache.h'
text=r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <vector>
HEADER
namespace xe {
template<class T> T round_up(T v,size_t n){return T((v+n-1)&~(n-1));}
namespace literals {constexpr size_t operator""_MiB(unsigned long long n){return n*1024*1024;}}
namespace memory {
enum class AllocationType{kCommit};enum class PageAccess{kExecuteReadWrite,kExecuteReadOnly,kReadWrite};
inline unsigned calls=0;inline bool fail=false;
void* AllocFixed(void* p,size_t n,AllocationType,PageAccess){++calls;(void)n;return fail?nullptr:p;}
}
}
struct global_critical_region {static auto Acquire(){static std::mutex m;return std::unique_lock<std::mutex>(m);}};
struct GuestFunction{};struct EmitFunctionInfo{struct{size_t total=0;}code_size;};
struct Cache {
 global_critical_region global_critical_region_;
 static constexpr size_t kGeneratedCodeSize=64,kIndirectionTableBase=0x80000000;
 struct UnwindReservation{size_t data_size=16,table_slot=0;uint8_t* entry_address=nullptr;};
 std::array<uint8_t,4096> memory;
 uint8_t* generated_code_execute_base_=memory.data();uint8_t* generated_code_write_base_=memory.data();uint8_t* indirection_table_base_=nullptr;
 size_t generated_code_offset_=0;std::atomic<size_t> generated_code_commit_mark_{0};
 std::vector<std::pair<uint64_t,GuestFunction*>> generated_code_map_;
 Cache(){memory.fill(0xA5);xe::memory::calls=0;xe::memory::fail=false;}
 Cache& self(){return *this;}UnwindReservation RequestUnwindReservation(uint8_t*){return {};}
 void FillCode(void* p,size_t n){std::memset(p,0xCC,n);}void FlushCodeRange(void*,size_t){}
 void PlaceCode(uint32_t,void*,const EmitFunctionInfo&,void*,UnwindReservation){}
 void OnCodePlaced(uint32_t,GuestFunction*,void*,size_t){}
 void PlaceGuestCode(uint32_t guest_address,void* machine_code,const EmitFunctionInfo& func_info,GuestFunction* function_info,void*& code_execute_address_out,void*& code_write_address_out){ CODE }
 uint32_t PlaceData(const void* data,size_t length){ DATA }
 void EnsureCommitted(size_t high_mark){ COMMIT }
};
int main(){
 std::array<uint8_t,80> payload;payload.fill(0x11);void *exec=nullptr,*write=nullptr;
 for(bool data:{false,true}){
  Cache c;auto before=c.memory;bool rejected=false;
  try{if(data)c.PlaceData(payload.data(),80);else{EmitFunctionInfo f;f.code_size.total=64;c.PlaceGuestCode(0,payload.data(),f,nullptr,exec,write);}}
  catch(const std::exception&){rejected=true;}
  assert(rejected);assert(c.memory==before);assert(c.generated_code_offset_==0);assert(xe::memory::calls==0);assert(c.generated_code_map_.empty());
 }
 {Cache c;auto before=c.memory;bool rejected=false;
  try{c.PlaceData(payload.data(),std::numeric_limits<size_t>::max());}catch(const std::exception&){rejected=true;}
  assert(rejected && c.memory==before && xe::memory::calls==0);}
 for(bool data:{false,true}){
  Cache c;auto before=c.memory;xe::memory::fail=true;bool rejected=false;
  try{if(data)c.PlaceData(payload.data(),16);else{EmitFunctionInfo f;f.code_size.total=16;c.PlaceGuestCode(0,payload.data(),f,nullptr,exec,write);}}
  catch(const std::exception&){rejected=true;}
  assert(rejected && c.memory==before);assert(c.generated_code_offset_==0);assert(c.generated_code_commit_mark_==0);assert(c.generated_code_map_.empty());
 }
 {Cache c;EmitFunctionInfo f;f.code_size.total=16;c.PlaceGuestCode(0,payload.data(),f,nullptr,exec,write);assert(c.generated_code_offset_==32);assert(c.memory[0]==0x11 && c.memory[16]==0xCC && c.memory[32]==0xA5);}
 std::puts("emucap_xenia_cache_bounds_test: ok");
}
'''
text=text.replace('HEADER',('#include "'+str(header)+'"') if header.exists() else '')
for k,v in [('CODE',code),('DATA',data),('COMMIT',commit)]:text=text.replace(' '+k+' ',' '+v+' ')
with tempfile.TemporaryDirectory(prefix='xenia-cache-test-') as d:
 cpp=Path(d)/'test.cpp';out=Path(d)/'test';cpp.write_text(text)
 subprocess.run([os.environ.get('CXX','clang++'),'-std=c++20','-Wall','-Wextra','-Werror','-pthread',str(cpp),'-o',str(out)],check=True)
 subprocess.run([str(out)],check=True)
