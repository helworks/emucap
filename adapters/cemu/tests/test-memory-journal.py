"""Inject allocation failures into the actual Cemu memory/input journal bodies."""
from pathlib import Path
import hashlib,os,subprocess,tempfile
A=Path(__file__).resolve().parents[1]
text=(A/'host/emucap_cemu.cpp').read_text()
def body(signature,source=text):
 start=source.index(signature);at=source.index('{',start);depth,end=1,at+1
 while depth:
  depth+=(source[end]=='{')-(source[end]=='}');end+=1
 return source[start:end]
write=body('auto write = []')+';'
guest=body('bool write_guest(')
buttons=body('\tvoid set_buttons(').replace(' override','')
table=text[text.index('struct Button {'):text.index('std::mutex g_frame_mutex')]
mmu_path=A/'work/Cemu/src/Cafe/HW/MMU/MMU.cpp'
mmu=body('bool memory_isAddressRangeAccessible(',mmu_path.read_text())
print('write_sha256='+hashlib.sha256(write.encode()).hexdigest())
print('buttons_sha256='+hashlib.sha256(buttons.encode()).hexdigest())
print('actual_mmu_body_sha256='+hashlib.sha256(mmu.encode()).hexdigest(),flush=True)
prefix=r'''
#include "emucap_cemu_replay.h"
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <new>
#include <cerrno>
using uint32=uint32_t;using MPTR=uint32_t;
using emucap_cemu_replay::LoggedInput;
std::vector<LoggedInput> g_log;
uint64_t g_frames=23;
uint64_t current_frame(){return g_frames;}
bool deterministic=true,accessible=true;
bool emucap_det_enabled(){return deterministic;}
std::array<uint8_t,8192> memory;
unsigned pointers=0;
std::atomic<uint32_t> g_emucap_vpad_hold{0};
long fail_allocation=-1;
void* operator new(std::size_t n){
 if(fail_allocation>0&&--fail_allocation==0)throw std::bad_alloc();
 if(auto* p=std::malloc(n?n:1))return p;
 throw std::bad_alloc();
}
void operator delete(void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}
struct MMURange{
 uint32 base,end;bool mapped;
 bool isMapped()const{return accessible&&mapped;}
 uint32 getBase()const{return base;}uint32 getEnd()const{return end;}
};
MMURange first_range{0x1000,0x3000,true},second_range{0x3000,0x4000,false};
std::array<MMURange*,2> g_mmuRanges{&first_range,&second_range};

void* memory_getPointerFromVirtualOffset(uint32_t a){++pointers;return memory.data()+(a-0x1000);}
'''
main=r'''
unsigned checks=0,failures=0;
void check(bool v,const char* message){++checks;if(!v){++failures;std::fprintf(stderr,"FAIL: %s\n",message);}}
void reset(){
 fail_allocation=-1;std::vector<LoggedInput>().swap(g_log);memory.fill(0x11);pointers=0;
 g_frames=23;deterministic=accessible=true;second_range.mapped=false;g_emucap_vpad_hold=0;errno=0;
}
int main(){
 auto write=make_write();Input backend;
 const uint8_t bytes[]={1,2,3,4};
 for(long which:{1L,2L}){
  reset();fail_allocation=which;bool threw=false,ok=false;
  try{ok=write(0x1004,bytes,sizeof(bytes));}catch(const std::bad_alloc&){threw=true;}
  fail_allocation=-1;
  check(!ok&&!threw,"memory journal allocation failure returns false, not an exception");
  check(errno==ENOMEM,"allocation rejection preserves ENOMEM cause");
  check(memory[4]==0x11&&memory[5]==0x11&&memory[6]==0x11&&memory[7]==0x11,"allocation rejection precedes guest byte mutation");
  check(pointers==0,"allocation rejection precedes memory copy pointer");
  check(g_log.empty()&&g_frames==23,"allocation rejection preserves journal and frame");
  check(write(0x1004,bytes,sizeof(bytes)),"ordinary write remains usable after allocation rejection");
  check(g_log.size()==1&&g_log[0].kind==1&&g_log[0].frame==23&&g_log[0].value==0x1004
        &&g_log[0].data==std::vector<uint8_t>({1,2,3,4}),"recovered write journals exactly one intact event");
  check(!std::memcmp(memory.data()+4,bytes,sizeof(bytes)),"recovered write publishes requested guest bytes");
 }
 reset();accessible=false;
 check(!write(0x1004,bytes,sizeof(bytes)),"inaccessible guest write rejects");
 check(g_log.empty()&&pointers==0&&memory[4]==0x11,"rejected guest mapping leaves no phantom log or write");
 reset();
 check(write(0x1ffe,bytes,sizeof(bytes)),"write crossing a page inside one mapped range succeeds");
 check(g_log.size()==1&&!std::memcmp(memory.data()+0xffe,bytes,sizeof(bytes)),"cross-page write journals and copies all bytes");
 reset();
 check(!write(0x2ffe,bytes,sizeof(bytes)),"write crossing mapped range into missing page rejects");
 check(g_log.empty()&&pointers==0&&memory[8190]==0x11&&memory[8191]==0x11,"mapped-prefix rejection never mutates partial bytes or journal");
 second_range.mapped=true;
 check(!write(0x2ffe,bytes,sizeof(bytes)),"original MMU does not coalesce adjacent ranges");
 check(g_log.empty()&&pointers==0,"adjacent-range rejection rolls back prepared event");
 for(uint64_t address:{uint64_t{0xffffffff},~uint64_t{0}}){
  reset();check(!write(address,bytes,sizeof(bytes)),"32/64-bit overflow request rejects");
  check(g_log.empty()&&pointers==0&&memory[4]==0x11,"overflow leaves no byte or phantom event");
 }
 reset();check(!write(0x1004,bytes,0)&&g_log.empty()&&pointers==0,"zero length rejects before publication");
 reset();fail_allocation=1;bool threw=false;
 try{backend.set_buttons(1);}catch(const std::bad_alloc&){threw=true;}
 fail_allocation=-1;
 check(threw&&g_emucap_vpad_hold==0&&g_log.empty(),"input log allocation already precedes VPAD publication");
 backend.set_buttons(1);
 check(g_emucap_vpad_hold==0x8000&&g_log.size()==1&&g_log[0].kind==0,"input retry logs before publishing one hold");
 reset();deterministic=false;fail_allocation=1;bool ok=false;threw=false;
 try{ok=write(0x1004,bytes,sizeof(bytes));}catch(const std::bad_alloc&){threw=true;}
 fail_allocation=-1;
 check(ok&&!threw&&g_log.empty()&&!std::memcmp(memory.data()+4,bytes,sizeof(bytes)),"non-deterministic path preserves direct unjournaled write");
 std::printf("Cemu journal-before-effects: %u checks, %u failures (MMU fixture, actual byte copy/journal)\n",checks,failures);
 return failures?1:0;
}
'''
with tempfile.TemporaryDirectory(prefix='cemu-memory-journal-')as tmp:
 tmp=Path(tmp);cpp=tmp/'test.cpp'
 cpp.write_text(prefix+mmu+table+guest+'\nclass Input{public:\n'+buttons+'\n};\nauto make_write(){'+write+'return write;}\n'+main)
 exe=tmp/'check'
 subprocess.run([os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-I'+str(A/'host'),str(cpp),'-o',str(exe)],check=True)
 raise SystemExit(subprocess.run([str(exe)]).returncode)
