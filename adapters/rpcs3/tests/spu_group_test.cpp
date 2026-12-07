#include "emucap_rpcs3_spu_group.h"
#include <array>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <vector>
namespace g=emucap_rpcs3::spu_group;
unsigned checks=0;
void check(bool value,const char*why){++checks;if(!value){std::cerr<<why<<"\n";std::exit(1);}}
template<class T>struct Atomic{T value{};T load()const{return value;}Atomic&operator=(T v){value=v;return *this;}};
struct Token{uint32_t id;};
struct Segment{int32_t type=1;uint32_t ls=0,size=16,addr=0x10000;};
struct Group{
 std::string name="actual fields";uint32_t id=0x04000100,max_num=2,mem_size=0x10000;int32_t type=0;
 Token*ct=nullptr;bool has_scheduler_context=true;uint32_t max_run=2;
 struct Prio{uint64_t all=0x123456789abcdef0ull;};
 Atomic<uint32_t>init{2};Atomic<Prio>prio;Atomic<uint32_t>run_state{3};Atomic<int32_t>exit_status{-2};
 Atomic<uint32_t>join_state{1},running{2},spurs_running{1},stop_count{3},wait_term_count{1};
 uint32_t waiter_spu_index=1;Token*waiter=nullptr;bool set_terminate=false;
 std::array<std::shared_ptr<Token>,8>threads;
 std::array<int8_t,256>threads_map;
 std::array<std::pair<uint32_t,std::vector<Segment>>,8>imgs;
 std::array<std::array<uint64_t,4>,8>args{};
 std::shared_ptr<Token>ep_run,ep_exception,ep_sysmodule;
 Group(){threads_map.fill(-1);}
};
int main(){
 Group native;auto spu=std::make_shared<Token>(Token{0x02000001});auto queue=std::make_shared<Token>(Token{0x8d000001});
 Token ppu{0x01000001},container{0x08000001};native.threads[0]=spu;native.threads_map[7]=0;
 native.imgs[0]={0x10,{{1,0x20,16,0x80000000}}};native.args[0][3]=0xfedcba9876543210ull;
 native.waiter=&ppu;native.ct=&container;native.ep_run=queue;
 g::References refs;std::string error;
 check(refs.add(g::ReferenceKind::spu,spu.get(),spu->id,error),"SPU ref");
 check(refs.add(g::ReferenceKind::ppu,&ppu,ppu.id,error),"PPU ref");
 check(refs.add(g::ReferenceKind::container,&container,container.id,error),"container ref");
 check(refs.add(g::ReferenceKind::queue,queue.get(),queue->id,error),"queue ref");
 uint64_t generation=5;unsigned verified=0;
 g::Boundary b{generation,[&](uint64_t requested,std::string&){++verified;return requested==generation;}};
 g::State first;check(g::capture(native,b,refs,first,error),"capture populated group");
 check(verified>=2,"generation verified around capture");
 auto perturb=[&](auto&field,auto replacement){auto old=field;field=replacement;g::State changed;
  check(g::capture(native,b,refs,changed,error)&&changed.words!=first.words,"field mutation changes state");field=old;};
 perturb(native.name,std::string("changed"));perturb(native.max_num,uint32_t{3});perturb(native.mem_size,uint32_t{0x20000});
 perturb(native.type,int32_t{-1});perturb(native.has_scheduler_context,false);perturb(native.max_run,uint32_t{1});
 perturb(native.init.value,uint32_t{1});perturb(native.prio.value.all,uint64_t{9});perturb(native.run_state.value,uint32_t{4});
 perturb(native.exit_status.value,int32_t{-3});perturb(native.join_state.value,uint32_t{2});perturb(native.running.value,uint32_t{1});
 perturb(native.spurs_running.value,uint32_t{2});perturb(native.stop_count.value,uint32_t{4});perturb(native.wait_term_count.value,uint32_t{2});
 perturb(native.waiter_spu_index,uint32_t{0});perturb(native.set_terminate,true);perturb(native.imgs[0].first,uint32_t{0x14});
 perturb(native.imgs[0].second[0].addr,uint32_t{0x90000000});perturb(native.imgs[0].second[0].ls,uint32_t{0x24});
 perturb(native.imgs[0].second[0].size,uint32_t{32});perturb(native.imgs[0].second[0].type,int32_t{2});
 perturb(native.args[0][3],uint64_t{1});
 native.threads_map[7]=-1;native.threads_map[8]=0;g::State changed;
 check(g::capture(native,b,refs,changed,error)&&changed.words!=first.words,"complete 256-entry map observed");
 native.threads_map[7]=0;native.threads_map[8]=-1;
 native.ep_exception=queue;check(g::capture(native,b,refs,changed,error)&&changed.words!=first.words,"all event endpoints observed");native.ep_exception.reset();
 g::State stable=first;g::References empty;
 check(!g::capture(native,b,empty,stable,error)&&stable.words==first.words,"unknown references fail atomically");
 verified=0;b.verify=[&](uint64_t,std::string&){return ++verified==1;};
 check(!g::capture(native,b,refs,stable,error)&&stable.words==first.words,"final lease revocation rejects output");
 b.verify={};check(!g::capture(native,b,refs,stable,error),"missing verifier is unsupported");
 check(!refs.add(g::ReferenceKind::ppu,spu.get(),0x01000002,error),"cross-kind pointer rejected");
 Group relocated=native;auto other=std::make_shared<Token>(*spu);auto otherq=std::make_shared<Token>(*queue);
 Token otherppu=ppu,otherct=container;relocated.threads[0]=other;relocated.ep_run=otherq;relocated.waiter=&otherppu;relocated.ct=&otherct;
 g::References moved;moved.add(g::ReferenceKind::spu,other.get(),other->id,error);moved.add(g::ReferenceKind::queue,otherq.get(),otherq->id,error);
 moved.add(g::ReferenceKind::ppu,&otherppu,ppu.id,error);moved.add(g::ReferenceKind::container,&otherct,container.id,error);
 b.verify=[](uint64_t,std::string&){return true;};check(g::capture(relocated,b,moved,changed,error)&&changed.words==first.words,"relocation preserves semantic group");
 check(native.threads[0]==spu&&native.ep_run==queue&&native.args[0][3]==0xfedcba9876543210ull,"capture preserves source");
 std::cout<<"spu_group: "<<checks<<" checks PASS\n";
}
