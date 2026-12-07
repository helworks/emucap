// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "mcp_transaction.h"
#include "native_replay.h"

namespace emucap_rpcs3::mcp_replay_ingress {
// Decode and reject unsupported ingress BEFORE acquiring the selected Common
// context. Replay::begin performs its independent Native cut/context preflight.
inline bool prepare_restore(emucap_producer::Producer& producer,
    const std::vector<uint8_t>& bytes,uint64_t frame,
    emucap_producer::InputCommit& context,std::string& error) {
  std::vector<uint8_t> raw;
  if(!native_replay::admit_identity(bytes,frame,raw,error))return false;
  emucap_rpcs3_replay::Snapshot snapshot;
  if(!emucap_rpcs3_replay::decode(raw,snapshot,error))return false;
  if(snapshot.frame!=frame){error="MCP bridge replay outer frame mismatch";return false;}
  uint64_t mask=0;
  for(const auto& event:snapshot.events){
    if(event.kind||event.region||!event.data.empty()||(event.address&~uint64_t{0xffff})){
      error="MCP bridge RAM/unknown replay ingress unsupported";return false;
    }
    mask=event.address;
  }
  return producer.prepare_restore_input(mask,context,error);
}

inline bool notify_validated(mcp::Gate& gate,emucap_producer::Producer& producer,
    const mcp::ReadBorrow& borrow,const emucap_producer::InputReceipt& receipt,
    std::string& error) {
  using namespace emucap_producer;
  if(!borrow.verify(error))return false;
  mcp::Tuple tuple;
  if(!gate.snapshot(borrow,tuple,error))return false;
  if(receipt.engaged!=(receipt.request.mask!=0)||receipt.status!=InputStatus::committed||
     receipt.purpose!=InputPurpose::restore||!receipt.serial||
     !mcp::same(receipt.target,producer.input_target())||
     tuple.phase!=mcp::Phase::restored||tuple.mask!=receipt.request.mask||
     tuple.common.serial!=receipt.serial||tuple.common.status!=receipt.status||
     tuple.common.purpose!=receipt.purpose||tuple.common.engaged!=receipt.engaged||
     !mcp::same(tuple.common.target,receipt.target)||
     tuple.common.request.mask!=receipt.request.mask||
     tuple.common.request.pointer.present||receipt.request.pointer.present){
    error="MCP bridge restore notify lacks its actual committed Common receipt";return false;
  }
  if(!borrow.verify(error))return false;
  const bool accepted=producer.notify_restore_validated();
  const bool held=borrow.verify(error); // POST also after a false notify.
  if(!accepted&&error.empty())error="Common rejected MCP restore validation";
  return accepted&&held;
}
}
