// Physical exclusion of snapshot readers against enrolled lifecycle operations.
// This does not serialize Native writers or certify hook/provider coverage.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace emucap_rpcs3::fxo_lifecycle {
class Gate {
public:
  class Reader {
  public:
    Reader() = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) noexcept;
    Reader& operator=(Reader&&) noexcept;
    ~Reader();
    bool valid() const;
    uint64_t epoch() const { return epoch_; }
    void reset();
  private:
    friend class Gate;
    Reader(Gate* gate,uint64_t epoch,std::thread::id owner):gate_(gate),epoch_(epoch),owner_(owner){}
    Gate* gate_=nullptr;
    uint64_t epoch_=0;
    std::thread::id owner_;
  };
  class Operation {
  public:
    Operation() = default;
    Operation(const Operation&) = delete;
    Operation& operator=(const Operation&) = delete;
    Operation(Operation&&) noexcept;
    Operation& operator=(Operation&&) noexcept;
    ~Operation();
    explicit operator bool() const { return gate_!=nullptr; }
    void reset();
  private:
    friend class Gate;
    explicit Operation(Gate* gate):gate_(gate){}
    Gate* gate_=nullptr;
  };
  struct State {
    uint64_t epoch,readers,operations;
    bool bound,revoked,poisoned;
  };

  // The Gate must outlive the real container and every token. Native bridges
  // must bind the actual container and instrument ALL mutator entry/exit paths.
  bool bind(const void* container,std::string& error);
  std::optional<Reader> try_read(const void* container,std::string& error);
  // Registers intent before waiting for readers. No internal mutex is held
  // across Native work/callbacks/joins. Other/nested operations can enter;
  // callers retain their existing writer-versus-writer Native discipline.
  // The caller must not hold a Native/IDM/other lock sought by a reader.
  std::optional<Operation> enter(const void* container,std::string& error);
  // Conservative alternative at callroots whose existing lock order cannot
  // safely wait. Failure authorizes NO Native lifecycle access or mutation.
  std::optional<Operation> try_enter(const void* container,std::string& error);
  // Nonblocking admission revocation precedes teardown. The subsequent enter
  // waits for retained readers before any destructive access can occur.
  bool revoke(const void* container,std::string& error);
  bool reopen(const void* container,std::string& error);
  State state() const;
private:
  bool identity(const void* container,std::string& error) const;
  bool advance_epoch(std::string& error);
  bool reader_valid(uint64_t epoch,std::thread::id owner) const;
  void release_reader(std::thread::id owner);
  void release_operation();
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  const void* container_=nullptr;
  uint64_t epoch_=0,readers_=0,operations_=0;
  bool revoked_=false,poisoned_=false;
  std::map<std::thread::id,uint64_t> readers_by_thread_;
};
}
