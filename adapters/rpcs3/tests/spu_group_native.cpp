#include "stdafx.h"
#include "Emu/Cell/lv2/sys_spu.h"
#include "Emu/Cell/SPUThread.h"
#include "emucap_rpcs3_kernel.h"
#include "emucap_rpcs3_spu_group.h"
#include <cstdlib>
#include <iostream>
namespace id_manager {thread_local u32 g_id=0x04000100;}
namespace logs {registerer::registerer(channel&){}}
namespace fmt {[[noreturn]]void raw_range_error(std::source_location,usz,usz){std::abort();}}
namespace g=emucap_rpcs3::spu_group;
bool instantiate_actual_spu_reference(const spu_thread&spu,emucap_rpcs3::kernel::References&refs,std::string&error){
 return refs.add_spu(spu,error);
}
uint64_t field(const g::State&s,const std::string&key){for(const auto&w:s.words)if(w.first==key)return w.second;std::abort();}
int main(){
 lv2_spu_group actual("group-native",2,100,0,nullptr,true,0x10000);
 g::State state;g::References refs;std::string error;unsigned n=0;
 auto check=[&](bool value){++n;if(!value){std::cerr<<"native group check "<<n<<" failed: "<<error<<"\n";std::exit(1);}};
 g::Boundary b{7,[](uint64_t gen,std::string&){return gen==7;}};
 check(g::capture(actual,b,refs,state,error));
 check(field(state,"init")==0);check(field(state,"running")==0);
 check(field(state,"slot.7.entry")==0);check(field(state,"slot.7.segments")==0);
 check(field(state,"slot.7.arg.3")==0);check(field(state,"map.255")==uint64_t(-1));
 check(field(state,"container")==0);check(field(state,"waiter")==0);
 actual.prio.raw().order=1234;g::State changed;
 check(g::capture(actual,b,refs,changed,error)&&changed.words!=state.words);
 const auto before=changed;actual.running=2;
 check(g::capture(actual,b,refs,changed,error)&&changed.words!=before.words);
 auto stable=changed;b.verify={};check(!g::capture(actual,b,refs,changed,error)&&changed.words==stable.words);
 std::cout<<"actual pinned lv2_spu_group constructor: "<<n<<" checks PASS (no SPU execution)\n";
}
