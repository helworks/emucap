// Semantic locals of the bounded sys_io config PPU continuation, not a Pad receipt.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_SYSIO_CONTINUATION_V1_H
#define EMUCAP_RPCS3_SYSIO_CONTINUATION_V1_H
#include "emucap_rpcs3_lifecycle_state.h"
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
namespace emucap_rpcs3::sysio_continuation {
using Origin=lifecycle_state::Origin;
using Verify=lifecycle_state::VerifyCut;
inline constexpr auto forever=std::numeric_limits<std::uint64_t>::max();
struct Key {std::uint32_t ppu=0,queue=0;bool operator==(const Key&)const=default;};
struct Owner {std::uint64_t tick=0,actor=0,sequence=0;bool operator==(const Owner&)const=default;};
struct Event {std::uint64_t source=0,data1=0,data2=0,data3=0;bool operator==(const Event&)const=default;};
enum class Delivery:std::uint64_t {none,dequeue,direct};
enum class Phase:std::uint64_t {bound,receive_armed,delivery_active,event_delivered,
  delay_registering,delay_blocked,notify_ready,notify_active,retry_blocked,notify_done,stopping,finished,unsupported};
enum class ActorPhase:std::uint64_t {dormant,ready,running,blocked,done};
struct CoreActor {std::uint32_t ppu=0;ActorPhase phase=ActorPhase::dormant;std::uint64_t deadline=forever,transition=0;};
struct Record {
  Key key;Phase phase=Phase::bound;Owner owner;Event event;Delivery delivery=Delivery::none;
  bool pending=false;std::uint64_t start_us=0,end_us=0,requested_us=0;
  std::uint32_t receive_result=0,exit_result=0;bool receive_returned=false,notify_ok=false,notify_invoked=false;
  bool operator==(const Record&)const=default;
};
struct Snapshot {std::vector<Record> records;bool operator==(const Snapshot&)const=default;};
class Ledger {
  struct Impl;
  std::shared_ptr<Impl> impl_;
public:
  // This token authorizes SIDECAR changes only. Native effects additionally
  // require the bridge's private actual NativeQueueSourceActor and pinned refs.
  class WriteLease {
    friend class Ledger;
    struct State;std::unique_ptr<State> state_;
    explicit WriteLease(std::unique_ptr<State>);
  public:
    WriteLease(WriteLease&&)noexcept;WriteLease& operator=(WriteLease&&)noexcept;~WriteLease();
    WriteLease(const WriteLease&)=delete;WriteLease& operator=(const WriteLease&)=delete;
    bool bind(Key,Owner,std::string&);
    bool arm(Key,Owner,std::string&);
    bool begin_delivery(Key,Event,Delivery,Owner,std::string&);
    bool end_delivery(Key,std::string&);
    bool received(Key,std::uint32_t result,Owner,std::string&);
    bool delay(Key,std::uint64_t start_us,std::uint64_t end_us,std::uint64_t requested_us,bool retry,Owner,std::string&);
    bool wake(Key,std::uint64_t guest_us,bool deadline,Owner,std::string&);
    bool notify_begin(Key,Owner,std::string&);
    bool notify_result(Key,bool,Owner,std::string&);
    bool skip_notify(Key,Owner,std::string&);
    bool finish(Key,std::uint32_t receive_result,bool terminal,Owner,std::string&);
  };
  class ReadLease {
    friend class Ledger;
    struct State;std::unique_ptr<State> state_;
    explicit ReadLease(std::unique_ptr<State>);
  public:
    ReadLease(ReadLease&&)noexcept;ReadLease& operator=(ReadLease&&)noexcept;~ReadLease();
    ReadLease(const ReadLease&)=delete;ReadLease& operator=(const ReadLease&)=delete;
    bool check(const Origin&,std::string&);
    bool capture(std::span<const CoreActor>,Snapshot&,std::string&);
  };
  Ledger();~Ledger();Ledger(const Ledger&)=delete;Ledger& operator=(const Ledger&)=delete;
  std::optional<WriteLease> try_write(std::string&);
  std::optional<ReadLease> try_read(const Origin&,Verify actual_cut,Verify retained,std::string&);
  std::optional<Key> find_queue(std::uint32_t)const;
};
}
#endif
