"""Run actual Xenia Region callbacks/logging with real Common request execution.
Backing memory/page protections/frame/clock are explicit fixtures; no Native Guest.
"""
from pathlib import Path
import argparse,hashlib,json,os,subprocess
HERE=Path(__file__).resolve().parent;P=argparse.ArgumentParser();P.add_argument('--evidence',type=Path,required=True);P.add_argument('--source',type=Path);A=P.parse_args()
out=A.evidence.resolve();out.mkdir(parents=True,exist_ok=False)
source=A.source or HERE.parent/'host/emucap_xenia.cpp';text=source.read_text();common=HERE.parent.parent/'_common'
def extract(signature):
 start=text.index(signature);at=text.index('{',start);depth=1;end=at+1
 while depth:
  if text[end]=='{':depth+=1
  elif text[end]=='}':depth-=1
  end+=1
 return text[start:end],{'signature':signature,'start':start,'end':end,'sha256':hashlib.sha256(text[start:end].encode()).hexdigest()}
logger,lb=extract('void log_write(');validate,vb=extract('bool virtual_range_readable(');ctor,cb=extract('explicit XeniaBackend(');ctor=ctor.replace('explicit XeniaBackend(', 'explicit ActualMemoryBackend(',1)
prefix=r"""
#define private public
#include "emucap_producer.h"
#undef private
#include "emucap_xenia_replay.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <new>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <type_traits>
int fail_after=0;unsigned allocation_faults=0;
void* operator new(std::size_t n){
 if(fail_after && --fail_after==0){++allocation_faults;throw std::bad_alloc();}
 if(auto* p=std::malloc(n?n:1))return p;
 throw std::bad_alloc();
}
void operator delete(void* p) noexcept{std::free(p);}
void operator delete(void* p,std::size_t) noexcept{std::free(p);}
using namespace emucap_producer;using emucap_xenia_replay::ReplayEvent;
namespace xe {
constexpr uint32_t kMemoryProtectRead=1,kMemoryProtectWrite=2;
struct Clock {inline static bool enabled=true;static bool emucap_deterministic(){return enabled;}};
struct Heap {
 uint32_t readonly_page=0xffffffff,missing_page=0xffffffff;
 bool QueryProtect(uint32_t page,uint32_t* p){if(page==missing_page)return false;*p=kMemoryProtectRead|(page==readonly_page?0:kMemoryProtectWrite);return true;}
};
struct Memory {
 std::array<uint8_t,256> physical{},virtual_bytes{};Heap heap;
 unsigned translations=0;
 void* TranslatePhysical(uint32_t a){++translations;return physical.data()+(a%128);}
 void* TranslateVirtual(uint32_t a){++translations;return virtual_bytes.data()+(a%128);}
 Heap* LookupHeap(uint32_t){return &heap;}
};
struct Emulator {Memory backing;Memory* memory(){return &backing;}};
}
xe::Emulator fixture;bool emulator_available=true;
xe::Emulator* emulator(){return emulator_available?&fixture:nullptr;}
constexpr uint64_t kPhysicalSize=512ull<<20;constexpr uint32_t kPageSize=4096;
static_assert(std::is_nothrow_move_constructible<ReplayEvent>::value,"vector growth must preserve prior events on failure");
std::mutex g_log_mutex;std::vector<ReplayEvent> g_input_log;
uint64_t current_frame(){return 7;}
"""
cls=r"""
class ActualMemoryBackend:public Backend{
public:
 std::string content_;std::vector<Region> regions_;
 std::string system()const override{return "x360";}
 std::string adapter()const override{return "xenia";}
 std::string build()const override{return "extracted-regions";}
 std::string content_path()const override{return content_;}
 std::vector<Region>& regions()override{return regions_;}
 std::vector<std::string> button_names()const override{return {};}
 void set_buttons(uint64_t)override{}
 void cpu_state(std::vector<CpuState>& out)override{out.clear();}
 bool save_state(std::vector<uint8_t>&,std::string&)override{return false;}
 bool load_state(const std::vector<uint8_t>&,std::string&)override{return false;}
 bool capture(FrameImage&,std::string&)override{return false;}
"""
tail=r"""
};
int checks=0,failures=0;unsigned next_fault=0;
void check(bool b,const char* s){++checks;if(!b){++failures;std::fprintf(stderr,"FAIL %s\n",s);}}
Json request(Producer& producer,const std::string& line){
 Json parsed;std::string error;if(!Json::parse(line,parsed,error))std::abort();
 auto job=std::make_shared<Producer::Job>();parsed.get("id").as_u64(job->id);job->method=parsed.get("method").as_string();job->params=parsed.get("params");
 producer.execute(job);Json result;if(!job->done||!Json::parse(job->reply,result,error))std::abort();return result;
}
void reset(){
 fixture.backing.physical.fill(0x11);fixture.backing.virtual_bytes.fill(0x22);fixture.backing.translations=0;
 fixture.backing.heap.readonly_page=0xffffffff;fixture.backing.heap.missing_page=0xffffffff;
 g_input_log={{3,0,0x1000,{}}};std::vector<ReplayEvent>(g_input_log).swap(g_input_log);
}
bool baseline_log(){return g_input_log.size()==1&&g_input_log[0].frame==3&&g_input_log[0].kind==0&&g_input_log[0].value==0x1000&&g_input_log[0].data.empty();}
int main(){
 ActualMemoryBackend backend("fixture.xex");Producer producer(backend);
 for(auto& region:backend.regions_){auto original=region.write;region.write=[original](uint64_t a,const uint8_t* p,size_t n){fail_after=next_fault;next_fault=0;return original(a,p,n);};}
 for(unsigned kind=1;kind<=2;++kind)for(unsigned stage=1;stage<=2;++stage){
  reset();const auto physical=fixture.backing.physical,virt=fixture.backing.virtual_bytes;const auto faults=allocation_faults;
  next_fault=stage;
  const std::string type=kind==1?"main":"vm";
  auto result=request(producer,"{\"id\":1,\"method\":\"write_memory\",\"params\":{\"memory_type\":\""+type+"\",\"address\":16,\"hex\":\"aabb\"}}");
  check(result.has("error")&&result.get("error").get("kind").as_string()=="emulator_error","actual Common executor rejects journal allocation exception");
  check(allocation_faults==faults+1,"selected payload/vector allocation fault was actually reached");
  check(fixture.backing.physical==physical&&fixture.backing.virtual_bytes==virt,"both RAM domains unchanged on either allocation fault");
  check(baseline_log(),"journal has strong exception guarantee on either allocation fault");
  check(fixture.backing.translations==0,"no translation or copy before journal preparation succeeds");
  auto retry=request(producer,"{\"id\":2,\"method\":\"write_memory\",\"params\":{\"memory_type\":\""+type+"\",\"address\":16,\"hex\":\"aabb\"}}");
  check(!retry.has("error"),"write retry succeeds through real Common executor");
  auto& bytes=kind==1?fixture.backing.physical:fixture.backing.virtual_bytes;
  check(bytes[16]==0xaa&&bytes[17]==0xbb,"retry publishes exact memory bytes");
  check(g_input_log.size()==2&&g_input_log[1].frame==7&&g_input_log[1].kind==kind&&g_input_log[1].value==16&&g_input_log[1].data==std::vector<uint8_t>({0xaa,0xbb}),"retry records exactly one complete event with original payload");
  uint64_t frame=0,digest=0;std::vector<ReplayEvent> decoded;std::string why;
  check(emucap_xenia_replay::decode_log(emucap_xenia_replay::encode_log(7,123,g_input_log),frame,digest,decoded,why)&&decoded.size()==2,"successful journal remains consumable by real replay codec");
 }
 const uint8_t payload[]={0xaa,0xbb};uint8_t out[2]={};
 for(unsigned idx=0;idx<2;++idx){
  const uint64_t limit=idx?1ull<<32:kPhysicalSize;auto& r=backend.regions_[idx];
  auto rejects=[&](uint64_t a,size_t n,const char* label){
   reset();const auto physical=fixture.backing.physical,virt=fixture.backing.virtual_bytes;
   const bool ok=r.write(a,payload,n);
   check(!ok&&fixture.backing.physical==physical&&fixture.backing.virtual_bytes==virt&&baseline_log()&&!fixture.backing.translations,label);
  };
  rejects(0,0,"zero-size write rejects before all effects");
  rejects(limit,1,"one-past-end write rejects before all effects");
  rejects(limit-1,2,"write crossing exact domain limit rejects before all effects");
  rejects(std::numeric_limits<uint64_t>::max(),2,"wrapped address write rejects before translation/copy/journal");
  reset();check(!r.read(std::numeric_limits<uint64_t>::max(),out,2)&&!fixture.backing.translations,"wrapped read rejects before translation");
  reset();check(r.write(limit-1,payload,1)&&g_input_log.size()==2&&g_input_log[1].value==uint32_t(limit-1),"exact last byte remains writable and journaled");
 }
 reset();fixture.backing.heap.readonly_page=0x2000;
 const auto virt=fixture.backing.virtual_bytes;
 check(!backend.regions_[1].write(0x1fff,payload,2)&&fixture.backing.virtual_bytes==virt&&baseline_log()&&!fixture.backing.translations,"full multi-page destination validated before journal/copy");
 reset();fixture.backing.heap.missing_page=0x3000;
 check(!backend.regions_[1].write(0x3000,payload,1)&&baseline_log()&&!fixture.backing.translations,"uncommitted VM rejects before effects");
 reset();check(!virtual_range_readable(fixture.memory(),1,std::numeric_limits<size_t>::max(),true),"VM length overflow rejects without wrapped loop");
 reset();check(!virtual_range_readable(fixture.memory(),1ull<<32,0,false),"empty VM domain end remains invalid");
 emulator_available=false;reset();
 check(!backend.regions_[0].write(0,payload,1)&&!backend.regions_[1].write(0,payload,1)&&baseline_log(),"missing emulator rejects writes before journal");
 emulator_available=true;reset();xe::Clock::enabled=false;
 check(backend.regions_[0].write(16,payload,2)&&fixture.backing.physical[16]==0xaa&&baseline_log(),"non-deterministic legacy write does not append replay events");
 std::printf("memory_journal_checks=%d failures=%d allocation_faults=%u\n",checks,failures,allocation_faults);return failures?1:0;
}
"""
cpp=out/'actual-memory-journal.cpp';cpp.write_text(prefix+logger+validate+cls+ctor+tail)
command=[os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-pthread','-I'+str(common),'-I'+str(HERE.parent/'host'),str(cpp),str(common/'emucap_producer.cpp'),'-lz','-o',str(out/'actual-memory-journal')]
build=subprocess.run(command,text=True,capture_output=True);(out/'compile.log').write_text(build.stdout+build.stderr)
run=subprocess.run([str(out/'actual-memory-journal')],text=True,capture_output=True) if build.returncode==0 else None
if run:(out/'run.log').write_text(run.stdout+run.stderr)
bindings=[{'path':str(p),'sha256':hashlib.sha256(p.read_bytes()).hexdigest()} for p in [source,common/'emucap_producer.cpp',common/'emucap_producer.h',HERE.parent/'host/emucap_xenia_replay.h',cpp,Path(__file__)]]
receipt={'passed':build.returncode==0 and run.returncode==0,'compile_exit':build.returncode,'test_exit':run.returncode if run else None,'sources':bindings,'extracted':[lb,vb,cb],'command':command,'native_guest':False,'scope':'actual Xenia constructor/Region callbacks/log_write/VM validation and real Common request executor; memory, page protection and clock/frame are explicit fixtures'}
(out/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(build.stdout+build.stderr);print(run.stdout+run.stderr if run else '')
raise SystemExit(0 if receipt['passed'] else 1)
