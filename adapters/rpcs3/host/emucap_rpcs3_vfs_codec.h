// Explicit opt-in framing. Integrity digest detects corruption, not hostile forgery.
#pragma once
#include "emucap_rpcs3_vfs_session.h"
namespace emucap_rpcs3::vfs {
inline constexpr size_t kMaxTapeWire=kMaxTapeBytes+kMaxRequests*256+64,kMaxInnerWire=16u<<20;
namespace wire {
using emucap_rpcs3_replay::detail::put;
using emucap_rpcs3_replay::detail::get;
inline void position(std::vector<uint8_t>& bytes,const Position& p){put(bytes,p.tick,8);put(bytes,p.actor,8);put(bytes,p.sequence,8);}
inline bool position(const std::vector<uint8_t>& bytes,size_t& at,Position& p){return get(bytes,at,p.tick,8)&&get(bytes,at,p.actor,8)&&get(bytes,at,p.sequence,8);}
inline bool scalar(const std::vector<uint8_t>& bytes,size_t& at,uint32_t& value,unsigned width=4){uint64_t v=0;if(!get(bytes,at,v,width))return false;value=static_cast<uint32_t>(v);return true;}
inline constexpr uint8_t tape_magic[8]={'R','P','C','V','F','T','1',0},outer_magic[8]={'R','P','C','V','F','S','1',0};
}
inline bool encode_tape(const Tape& tape,std::vector<uint8_t>& out,std::string& error) {
 if(!nonzero(tape.base)||tape.entries.size()>kMaxRequests)return reject(error,"VFS tape identity/count invalid");
 size_t total=0;Position previous{};
 for(size_t i=0;i<tape.entries.size();++i){
  const auto& entry=tape.entries[i];auto request=entry.request;
  if(!normalize(request,error)||!same(request,entry.request)||request.id!=i+1||
     (i&&!after(request.issue,previous))||entry.delivery.tick!=request.issue.tick||entry.delivery.actor!=request.issue.actor||
     entry.delivery.sequence<=request.issue.sequence||entry.result.error<0||entry.result.error>4095||
     entry.result.fd>=3+kMaxHandles||entry.result.bytes.size()>kMaxTapeBytes-total||
     (!entry.result.bytes.empty()&&(request.op!=Op::read||entry.result.error||entry.result.bytes.size()>request.count)))
   return reject(error,"VFS tape entry shape/order/bound invalid");
  total+=entry.result.bytes.size();previous=entry.delivery;
 }
 std::vector<uint8_t> bytes(wire::tape_magic,wire::tape_magic+8);wire::put(bytes,1,4);
 bytes.insert(bytes.end(),tape.base.begin(),tape.base.end());wire::put(bytes,tape.entries.size(),2);
 for(const auto& entry:tape.entries){
  const auto& request=entry.request;wire::put(bytes,request.id,8);wire::position(bytes,request.issue);
  wire::put(bytes,static_cast<uint8_t>(request.op),1);wire::put(bytes,request.path.size(),2);
  bytes.insert(bytes.end(),request.path.begin(),request.path.end());wire::put(bytes,request.flags,4);wire::put(bytes,request.fd,4);wire::put(bytes,request.count,8);
  wire::position(bytes,entry.delivery);wire::put(bytes,static_cast<uint32_t>(entry.result.error),4);wire::put(bytes,entry.result.fd,4);wire::put(bytes,entry.result.bytes.size(),4);
  bytes.insert(bytes.end(),entry.result.bytes.begin(),entry.result.bytes.end());
 }
 if(bytes.size()>kMaxTapeWire)return reject(error,"VFS tape wire bound exceeded");
 out.swap(bytes);error.clear();return true;
}
inline bool decode_tape(const std::vector<uint8_t>& bytes,Tape& out,std::string& error) {
 if(bytes.size()<46||bytes.size()>kMaxTapeWire||std::memcmp(bytes.data(),wire::tape_magic,8))
  return reject(error,"VFS tape magic/size invalid");
 size_t at=8;uint64_t version=0,count=0;
 if(!wire::get(bytes,at,version,4)||version!=1)return reject(error,"VFS tape version unsupported");
 Tape tape;std::copy_n(bytes.begin()+at,32,tape.base.begin());at+=32;
 if(!wire::get(bytes,at,count,2)||count>kMaxRequests||count>(bytes.size()-at)/87)
  return reject(error,"VFS tape entry count invalid");
 tape.entries.reserve(static_cast<size_t>(count));
 for(uint64_t i=0;i<count;++i){
  Entry entry;uint64_t op=0,length=0;uint32_t code=0,byte_count=0;
  if(!wire::get(bytes,at,entry.request.id,8)||!wire::position(bytes,at,entry.request.issue)||!wire::get(bytes,at,op,1)||
     !wire::get(bytes,at,length,2)||length>kMaxGuestPath||length>bytes.size()-at)
   return reject(error,"VFS tape request truncated/oversized");
  entry.request.op=static_cast<Op>(op);entry.request.path.assign(bytes.begin()+at,bytes.begin()+at+length);at+=static_cast<size_t>(length);
  if(!wire::scalar(bytes,at,entry.request.flags)||!wire::scalar(bytes,at,entry.request.fd)||!wire::get(bytes,at,entry.request.count,8)||
     !wire::position(bytes,at,entry.delivery)||!wire::scalar(bytes,at,code)||code>4095||
     !wire::scalar(bytes,at,entry.result.fd)||!wire::scalar(bytes,at,byte_count)||byte_count>kMaxTapeBytes||byte_count>bytes.size()-at)
   return reject(error,"VFS tape result truncated/oversized");
  entry.result.error=static_cast<int>(code);entry.result.bytes.assign(bytes.begin()+at,bytes.begin()+at+byte_count);at+=byte_count;tape.entries.push_back(std::move(entry));
 }
 if(at!=bytes.size())return reject(error,"VFS tape has trailing bytes");
 std::vector<uint8_t> canonical;if(!encode_tape(tape,canonical,error)||canonical!=bytes)return reject(error,"VFS tape is not canonical");
 using std::swap;swap(out,tape);error.clear();return true;
}
inline bool pack(const std::vector<uint8_t>& inner,const Tape& tape,const emucap_rpcs3_replay::identity::Identity& actual,std::vector<uint8_t>& out,std::string& error) {
 if(inner.size()>kMaxInnerWire)return reject(error,"VFS inner journal exceeds profile bound");
 emucap_rpcs3_replay::identity::Identity identity;emucap_rpcs3_replay::Snapshot snapshot;std::vector<uint8_t> raw,tape_bytes;
 if(!emucap_rpcs3_replay::identity::unpack(inner,actual,identity,snapshot,raw,error)||!encode_tape(tape,tape_bytes,error))return false;
 std::vector<uint8_t> bytes(wire::outer_magic,wire::outer_magic+8);
 wire::put(bytes,1,4);wire::put(bytes,tape_bytes.size(),8);wire::put(bytes,inner.size(),8);bytes.resize(60);
 bytes.insert(bytes.end(),tape_bytes.begin(),tape_bytes.end());bytes.insert(bytes.end(),inner.begin(),inner.end());
 Hash hash;hash.Update(bytes.data(),28);hash.Update(bytes.data()+60,bytes.size()-60);const auto digest=hash.Finish();
 std::copy(digest.begin(),digest.end(),bytes.begin()+28);out.swap(bytes);error.clear();return true;
}
inline bool unpack(const std::vector<uint8_t>& bytes,const emucap_rpcs3_replay::identity::Identity& actual,std::vector<uint8_t>& inner,Tape& tape,std::string& error) {
 if(bytes.size()<60||bytes.size()>60+kMaxTapeWire+kMaxInnerWire||std::memcmp(bytes.data(),wire::outer_magic,8))
  return reject(error,"VFS outer version/magic/size invalid");
 size_t at=8;uint64_t version=0,tape_size=0,inner_size=0;
 if(!wire::get(bytes,at,version,4)||version!=1||!wire::get(bytes,at,tape_size,8)||tape_size>kMaxTapeWire||
    !wire::get(bytes,at,inner_size,8)||inner_size>kMaxInnerWire||tape_size>bytes.size()-60||inner_size!=bytes.size()-60-tape_size)
  return reject(error,"VFS outer version/length invalid");
 Hash hash;hash.Update(bytes.data(),28);hash.Update(bytes.data()+60,bytes.size()-60);const auto digest=hash.Finish();
 if(!std::equal(digest.begin(),digest.end(),bytes.begin()+28))return reject(error,"VFS outer integrity mismatch");
 std::vector<uint8_t> encoded(bytes.begin()+60,bytes.begin()+60+tape_size),candidate(bytes.begin()+60+tape_size,bytes.end()),raw;
 Tape decoded;emucap_rpcs3_replay::identity::Identity identity;emucap_rpcs3_replay::Snapshot snapshot;
 if(!decode_tape(encoded,decoded,error)||!emucap_rpcs3_replay::identity::unpack(candidate,actual,identity,snapshot,raw,error))return false;
 inner.swap(candidate);using std::swap;swap(tape,decoded);error.clear();return true;
}
} // namespace emucap_rpcs3::vfs
