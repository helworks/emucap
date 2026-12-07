#include "emucap_rpcs3_kernel.h"
#include "legacy-kernel.h"
#include "emucap_rpcs3_replay_session.h"
#include <deque>
#include <iostream>
#include <cstdlib>
namespace k=emucap_rpcs3::kernel;namespace old=emucap_rpcs3::legacy_kernel;
namespace replay=emucap_rpcs3_replay;
template<class T>struct Atomic{T value;T load()const{return value;}};
struct Queue{uint32_t id=0x8d000001,protocol=1,type=1,size=8;uint64_t name=9,key=10;Atomic<uint32_t>exists{1};
 void*sq=nullptr;void*pq=nullptr;std::deque<std::tuple<uint64_t,uint64_t,uint64_t,uint64_t>>events;};
void check(bool v,const char*s){if(!v){std::cerr<<s<<"\n";std::exit(1);}}
template<class State>uint64_t digest(const State&s){uint64_t h=1469598103934665603ull;for(const auto&w:s.words){
 for(unsigned char c:w.first){h^=c;h*=1099511628211ull;}for(unsigned n=0;n<8;++n){h^=(w.second>>(8*n))&255;h*=1099511628211ull;}
 }return h;}
int main(){
 Queue q;k::References refs;old::References legacy_refs;k::State now;old::State prior;std::string error;
 check(k::capture_event_queue(q.id,q,refs,now,error)&&old::capture_event_queue(q.id,q,legacy_refs,prior,error),"capture actual old/new visitors");
 bool schema=false;for(const auto&w:now.words)if(w.first=="schema"&&w.second==2)schema=true;
 check(schema,"event queue schema2 must explicitly identify added SPU queue words");
 check(digest(now)!=digest(prior),"empty SPU queue deliberately changes kernel digest");
 replay::ObservedWitness old_witness;old_witness.domains={1,2,digest(prior),4};
 replay::ReplaySession session;std::vector<uint8_t>bytes;replay::Position position{7,1,9};
 check(session.save(3,position,old_witness,bytes,error)&&session.begin(bytes,3,error),"legacy witness encoded and restored structurally");
 auto result=session.checkpoint(3,position,[](const auto&,std::string&){return true;},
   [&](replay::ObservedWitness&value,std::string&){value.domains={1,2,digest(now),4};return true;},error);
 check(result==replay::ReplaySession::Checkpoint::failed&&error=="RPC replay four-domain witness mismatch","old save must fail witness; never accepted under schema2");
 std::cout<<"kernel_schema: actual legacy/new visitors; empty queue digest changed; RPCRPL2 old witness rejected PASS\n";
}
