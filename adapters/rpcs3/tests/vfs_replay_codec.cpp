#include <iostream>
#include "emucap_rpcs3_vfs_codec.h"
using namespace emucap_rpcs3::vfs;
unsigned checks=0;void check(bool v,const char* why){++checks;if(!v)throw std::runtime_error(why);}
int main(){
 try{
 std::string error;Tape tape;tape.base.fill(7);
 Entry entry;entry.request={1,{10,0x1000001,4},Op::open,"/emucap_ro/a",0,0,0};entry.delivery={10,0x1000001,5};entry.result.fd=3;tape.entries.push_back(entry);
 std::vector<uint8_t> wire;check(encode_tape(tape,wire,error),"encode typed tape");
 Tape decoded;check(decode_tape(wire,decoded,error)&&decoded.base==tape.base&&decoded.entries.size()==1&&same(decoded.entries[0].request,entry.request)&&same(decoded.entries[0].delivery,entry.delivery)&&decoded.entries[0].result.fd==3,"decode typed tape");
 auto untouched=decoded;const std::vector<uint8_t> sentinel{99,98};auto output=sentinel;
 auto malformed=tape;malformed.entries[0].request.path="/emucap_ro/./a";
 check(!encode_tape(malformed,output,error)&&output==sentinel,"noncanonical encoder rejects without output");
 auto trunc=wire;trunc.pop_back();check(!decode_tape(trunc,decoded,error)&&decoded.entries.size()==untouched.entries.size()&&same(decoded.entries[0].request,entry.request),"truncation preserves decoded output");
 auto trailing=wire;trailing.push_back(0);check(!decode_tape(trailing,decoded,error),"trailing tape byte rejects");
 auto bad_version=wire;bad_version[8]^=1;check(!decode_tape(bad_version,decoded,error),"explicit version rejects");
 emucap_rpcs3_replay::identity::Identity identity;for(auto& domain:identity.domains)domain.fill(8);
 emucap_rpcs3_replay::Snapshot snapshot;std::vector<uint8_t> raw,inner,envelope;
 check(emucap_rpcs3_replay::encode(snapshot,raw,error)&&emucap_rpcs3_replay::identity::pack(identity,raw,inner,error),"actual identityv2 inner fixture");
 check(pack(inner,tape,identity,envelope,error),"VFS outer envelope");
 std::vector<uint8_t> actual;check(unpack(envelope,identity,actual,decoded,error)&&actual==inner&&decoded.base==tape.base,"outer preserves identityv2 exact bytes");
 auto corrupt=envelope;corrupt.back()^=1;actual=sentinel;
 check(!unpack(corrupt,identity,actual,decoded,error)&&actual==sentinel,"checksum failure atomic inner");
 auto wrong_size=envelope;wrong_size[12]^=1;check(!unpack(wrong_size,identity,actual,decoded,error)&&actual==sentinel,"length failure atomic");
 check(!unpack(inner,identity,actual,decoded,error),"opt-in outer never admits legacy unbound journal");
 auto huge=tape;huge.entries.resize(kMaxRequests+1);check(!encode_tape(huge,output,error)&&output==sentinel,"request limit before output");
 std::cout<<"VFS codec checks="<<checks<<" PASS\n";return 0;
 }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
}
