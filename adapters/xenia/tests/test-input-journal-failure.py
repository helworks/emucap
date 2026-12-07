"""Extract actual Xenia button publication and use the real Common ingress.
Allocator failure is armed only at the Native method call; no Guest is claimed.
"""
from pathlib import Path
import argparse,hashlib,json,os,subprocess
HERE=Path(__file__).resolve().parent
P=argparse.ArgumentParser();P.add_argument('--evidence',type=Path,required=True);P.add_argument('--source',type=Path);A=P.parse_args()
out=A.evidence.resolve();out.mkdir(parents=True,exist_ok=False)
source=A.source or HERE.parent/'host/emucap_xenia.cpp'
common=HERE.parent.parent/'_common'
text=source.read_text()
def extract(signature):
 start=text.index(signature);at=text.index('{',start);depth=1;end=at+1
 while depth:
  if text[end]=='{':depth+=1
  elif text[end]=='}':depth-=1
  end+=1
 return text[start:end],{'signature':signature,'start':start,'end':end,'sha256':hashlib.sha256(text[start:end].encode()).hexdigest()}
buttons=text[text.index('struct Button {'):text.index('std::atomic<uint16_t> g_pad_buttons')]
logger,lb=extract('void log_input(')
method,mb=extract('void set_buttons(')
method=method.replace('void set_buttons(', 'void actual_set_buttons(',1).replace(' override {',' {',1)
prefix=r"""
#include "emucap_producer.h"
#include "emucap_xenia_replay.h"
#include <atomic>
#include <mutex>
#include <new>
#include <cstdlib>
#include <cstdio>
#include <cstring>
static bool fail_allocation=false;
static unsigned allocation_failures=0;
void* operator new(std::size_t size){
 if(fail_allocation){fail_allocation=false;++allocation_failures;throw std::bad_alloc();}
 if(void* p=std::malloc(size?size:1))return p;
 throw std::bad_alloc();
}
void operator delete(void* p) noexcept {std::free(p);}
void operator delete(void* p,std::size_t) noexcept {std::free(p);}
using namespace emucap_producer;
using emucap_xenia_replay::ReplayEvent;
namespace xe {struct Clock {static bool emucap_deterministic(){return true;}};}
std::atomic<uint16_t> g_pad_buttons{0};
std::mutex g_log_mutex;std::vector<ReplayEvent> g_input_log;
uint64_t current_frame(){return 7;}
"""
cls=r"""
class ActualButtonBackend:public Backend {
public:
 std::vector<Region> ranges;
 bool fail_next_journal=false;
 std::string system()const override{return "x360";}
 std::string adapter()const override{return "xenia";}
 std::string build()const override{return "extracted-button-body";}
 std::string content_path()const override{return "";}
 std::vector<Region>& regions()override{return ranges;}
 std::vector<std::string> button_names()const override{std::vector<std::string> n;for(auto b:kButtons)n.push_back(b.name);return n;}
 void cpu_state(std::vector<CpuState>& out)override{out.clear();}
 bool save_state(std::vector<uint8_t>&,std::string&)override{return false;}
 bool load_state(const std::vector<uint8_t>&,std::string&)override{return false;}
 bool capture(FrameImage&,std::string&)override{return false;}
 void set_buttons(uint64_t mask)override{
  fail_allocation=fail_next_journal;fail_next_journal=false;
  actual_set_buttons(mask);
 }
"""
tail=r"""
};
int checks=0,failures=0;
void check(bool b,const char* s){++checks;if(!b){++failures;std::fprintf(stderr,"FAIL %s\n",s);}}
Json call(Producer& p,const char* line){Json j;std::string e;const auto raw=p.handle_line_now(line);if(!Json::parse(raw,j,e))std::abort();return j;}
uint64_t number(const Json& j){uint64_t x=0;j.as_u64(x);return x;}
int main(){
 ActualButtonBackend backend;Producer p(backend);
 auto accepted=call(p,R"({"id":1,"method":"set_input","params":{"buttons":["a"]}})");
 check(!accepted.has("error")&&g_pad_buttons==0x1000&&g_input_log.size()==1,"real ingress publishes A and one journal event");
 check(g_input_log[0].frame==7&&g_input_log[0].value==0x1000,"journal records actual frame and XInput bits");
 // Exact one-element capacity ensures both failure cases must grow the journal.
 std::vector<ReplayEvent>(g_input_log).swap(g_input_log);
 backend.fail_next_journal=true;
 auto rejected=call(p,R"({"id":2,"method":"set_input","params":{"buttons":["b"]}})");
 check(rejected.has("error"),"journal allocation failure rejects the actual public input ingress");
 check(allocation_failures==1,"fault was reached in actual button body");
 check(g_pad_buttons==0x1000,"failed B request preserves previously published native A");
 check(g_input_log.size()==1&&g_input_log[0].value==0x1000,"failed B request preserves journal");
 auto status=call(p,R"({"id":3,"method":"status"})");
 check(number(status.get("result").get("input_override").get("pressed_mask"))==1,"failed input preserves Common observable held mask");
 backend.fail_next_journal=true;
 auto clear=call(p,R"({"id":4,"method":"set_input","params":{"buttons":[]}})");
 check(clear.has("error"),"journal allocation failure rejects actual clear ingress");
 check(allocation_failures==2,"clear fault reached journal allocation");
 check(g_pad_buttons==0x1000,"failed clear preserves native held A");
 check(g_input_log.size()==1,"failed clear does not publish an event");
 auto again=call(p,R"({"id":5,"method":"set_input","params":{"buttons":["a"]}})");
 check(!again.has("error")&&g_input_log.size()==1,"same held input needs no duplicate event");
 auto ok=call(p,R"({"id":6,"method":"set_input","params":{"buttons":["b"]}})");
 check(!ok.has("error")&&g_pad_buttons==0x2000&&g_input_log.size()==2,"retry after allocation failure records and publishes B");
 auto bad=call(p,R"({"id":7,"method":"set_input","params":{"buttons":["invalid"]}})");
 check(bad.has("error")&&g_pad_buttons==0x2000&&g_input_log.size()==2,"invalid button name rejects before Native and journal effects");
 auto port=call(p,R"({"id":8,"method":"set_input","params":{"buttons":["a"],"port":1}})");
 check(port.has("error")&&g_pad_buttons==0x2000&&g_input_log.size()==2,"invalid port rejects before Native and journal effects");
 auto step=call(p,R"({"id":9,"method":"step","params":{"frames":0}})");
 check(step.has("error")&&g_pad_buttons==0x2000&&g_input_log.size()==2,"invalid step count preserves button publication");
 auto final_clear=call(p,R"({"id":10,"method":"set_input","params":{"buttons":[]}})");
 check(!final_clear.has("error")&&g_pad_buttons==0&&g_input_log.size()==3&&g_input_log.back().value==0,"valid clear publishes release and journal");
 p.stop();
 backend.fail_next_journal=true;
 auto stopped=call(p,R"({"id":11,"method":"set_input","params":{"buttons":["a"]}})");
 check(stopped.has("error")&&g_pad_buttons==0&&g_input_log.size()==3,"terminal stop rejects later input without Native or journal effects");
 check(backend.fail_next_journal&&allocation_failures==2,"stop rejection never enters the Native button method");
 std::printf("input_journal_checks=%d failures=%d allocation_faults=%u\\n",checks,failures,allocation_failures);
 return failures?1:0;
}
"""
cpp=out/'actual-input-journal.cpp';cpp.write_text(prefix+buttons+logger+cls+method+tail)
command=[os.environ.get('CXX','c++'),'-std=c++17','-Wall','-Wextra','-Werror','-pthread','-I'+str(common),'-I'+str(HERE.parent/'host'),str(cpp),str(common/'emucap_producer.cpp'),'-lz','-o',str(out/'actual-input-journal')]
build=subprocess.run(command,text=True,capture_output=True);(out/'compile.log').write_text(build.stdout+build.stderr)
run=subprocess.run([str(out/'actual-input-journal')],text=True,capture_output=True) if build.returncode==0 else None
if run:(out/'run.log').write_text(run.stdout+run.stderr)
bindings=[{'path':str(p),'sha256':hashlib.sha256(p.read_bytes()).hexdigest()} for p in [source,common/'emucap_producer.cpp',common/'emucap_producer.h',HERE.parent/'host/emucap_xenia_replay.h',cpp,Path(__file__)]]
receipt={'passed':build.returncode==0 and run.returncode==0,'compile_exit':build.returncode,'test_exit':run.returncode if run else None,'sources':bindings,'extracted':[lb,mb],'command':command,'native_guest':False,'scope':'actual Xenia button/log bodies + real Common input ingress; Native emulator not linked'}
(out/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
print(build.stdout+build.stderr);print(run.stdout+run.stderr if run else '')
raise SystemExit(0 if receipt['passed'] else 1)
