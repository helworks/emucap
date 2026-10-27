// Native facade for the process-lived FXO lifecycle gate. No Native layout changes.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_NATIVE_FXO_LIFETIME_V1_H
#define EMUCAP_RPCS3_NATIVE_FXO_LIFETIME_V1_H
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace emucap_rpcs3::native_fxo_lifetime {
bool enabled();

// Used inside the actual typemap primitives BEFORE any metadata access.
// Admission is nonblocking: callers may already own Native/linkage/IDM locks.
// A rejected operation must terminate the private transaction before mutation,
// never continue as if the Native object had been created.
class Operation {
public:
  explicit Operation(const void* actual_container);
  ~Operation();
  Operation(const Operation&)=delete;
  Operation& operator=(const Operation&)=delete;
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The real out-of-line frame owns Operation through the complete Native body,
// including callbacks/local destruction and the second postponed-init drain.
// Recipe callbacks capture references only: constructing them performs no FXO
// access. This does not certify cleanup in Native -fno-exceptions callers.
void outer_root_v1(const void* actual_container, const std::function<void()>& body);

// A unique versioned OUTER frame is required at the actual callsite. Merely
// changing Native template bodies could bind an old cached COMDAT definition.
template<class NativeMap> class AccessV1 {
  NativeMap* map_;
  Operation operation_;
public:
  // Postfix-expression construction precedes function argument evaluation.
  // The proxy owns the operation until the full-expression ends, AFTER those
  // argument temporaries are destroyed. A named proxy retains it for its scope.
  explicit AccessV1(NativeMap* map):map_(map),operation_(map){}
  template<class... Types,class... Args> decltype(auto) init(Args&&... args) {
    if constexpr(sizeof...(Types))
      return map_->template init<Types...>(std::forward<Args>(args)...);
    else return map_->init(std::forward<Args>(args)...);
  }
  template<template<class...> class Type,class... Args> decltype(auto) init(Args&&... args) {
    return map_->template init<Type>(std::forward<Args>(args)...);
  }
  template<class Type> void need(){map_->template need<Type>();}
  void reset(){map_->reset();}
  void clear(){map_->clear();}
  template<class Serial> void save(Serial& serial){map_->save(serial);}
};
template<class NativeMap> AccessV1<NativeMap> access_v1(NativeMap* map){return AccessV1<NativeMap>(map);}

class Reader {
public:
  Reader();
  ~Reader();
  Reader(Reader&&) noexcept;
  Reader& operator=(Reader&&) noexcept;
  Reader(const Reader&)=delete;
  Reader& operator=(const Reader&)=delete;
  bool valid() const;
  bool nonempty_verified() const;
  uint64_t epoch() const; // Provenance metadata only; never a Guest digest.
private:
  friend bool try_read(Reader&,std::string&);
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Before the FIRST g_fxo access; retains physical exclusion through publication.
bool try_read(Reader&,std::string& error);
// FIRST teardown seam, before abort/join/semi-destruction. Revoke immediately;
// the initial conservative facade rejects contended teardown before mutation.
// It never waits while an unaudited caller may retain Native locks. No token is
// held over callbacks/joins, and a reader is never reset by another thread.
void revoke_before_teardown();
// Init entry may reopen only after the old instance is idle; failure keeps
// observation unavailable and never invents a new lifetime for old tokens.
void reopen_for_init();
}
#endif // EMUCAP_RPCS3_NATIVE_FXO_LIFETIME_V1_H
