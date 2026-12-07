#include "emucap_rpcs3_kernel.h"
#include <cstdlib>
#include <iostream>
#include <deque>
#include <tuple>
namespace k=emucap_rpcs3::kernel;
unsigned checks=0;
void check(bool v,const char*why){++checks;if(!v){std::cerr<<why<<"\n";std::exit(1);}}
struct Cpu {uint32_t id;Cpu*next_cpu=nullptr;};
template<class T>struct Atom{T value{};T load()const{return value;}};
struct Queue {
 uint32_t id=0x8d000001,protocol=1;uint8_t type=2,size=8;uint64_t name=9,key=10;
 Atom<uint32_t>exists{1};Cpu*sq=nullptr;Cpu*pq=nullptr;
 std::deque<std::tuple<uint64_t,uint64_t,uint64_t,uint64_t>>events;
};
uint64_t word(const k::State&s,const std::string&name){for(const auto&w:s.words)if(w.first==name)return w.second;std::abort();}
int main(){
 Cpu a{0x02000001},b{0x02000002},x{a.id},y{b.id};a.next_cpu=&b;x.next_cpu=&y;
 Cpu p{0x01000001};Queue q,r;q.sq=&a;r.sq=&x;q.pq=r.pq=&p;
 k::References refs,moved;std::string error;
 check(refs.add_spu(a,error)&&refs.add_spu(b,error)&&refs.add_ppu(p,error),"register typed SPU+PPU");
 check(moved.add_spu(x,error)&&moved.add_spu(y,error)&&moved.add_ppu(p,error),"relocated refs");
 k::State first,second;check(k::capture_event_queue(q.id,q,refs,first,error),"capture SPU event queue");
 check(word(first,"spu_waiter.count")==2&&word(first,"spu_waiter.0")==a.id&&word(first,"spu_waiter.1")==b.id,"ordered SPU waiter IDs");
 check(word(first,"waiter.count")==1&&word(first,"waiter.0")==p.id,"PPU remains independently typed");
 check(k::capture_event_queue(r.id,r,moved,second,error)&&first.words==second.words,"host relocation invariant");
 check(q.sq==&a&&a.next_cpu==&b&&b.next_cpu==nullptr&&q.events.empty(),"source queue not consumed");
 auto stable=first;
 q.sq=reinterpret_cast<Cpu*>(uintptr_t{1});
 check(!k::capture_event_queue(q.id,q,refs,first,error)&&first.words==stable.words,"unknown token rejected atomically");
 q.sq=&p;check(!k::capture_event_queue(q.id,q,refs,first,error)&&first.words==stable.words,"PPU token cannot be SPU waiter");
 q.sq=&b;check(k::capture_event_queue(q.id,q,refs,second,error)&&second.words!=stable.words,"queue head mutation detected");
 check(!refs.add_spu(a,error),"duplicate SPU ref rejected");
 Cpu alias{a.id};check(!refs.add_spu(alias,error),"duplicate SPU ID rejected");
 check(!refs.add_ppu(a,error)&&!refs.add_spu(p,error),"cross-kind address registration rejected");
 a.next_cpu=&a;k::References cycle;check(cycle.add_spu(a,error),"cycle ref enrollment");
 q.sq=&a;check(!k::capture_event_queue(q.id,q,cycle,first,error)&&first.words==stable.words,"cycle rejected atomically");
 Cpu invalid{0};check(!refs.add_spu(invalid,error),"zero SPU ID rejected");
 std::cout<<"spu_kernel: "<<checks<<" checks PASS\n";
}
