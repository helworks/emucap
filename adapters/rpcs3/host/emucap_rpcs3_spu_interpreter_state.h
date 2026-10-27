// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
struct spu_interpreter_rt;
struct spu_interpreter_rt_base;
namespace emucap_rpcs3::spu_interpreter_state {
// Opaque identity, compared only: never invoked, hashed or serialized.
using Code=void(*)();
inline constexpr std::size_t role_count=200,lut_count=2048;
inline constexpr std::array<std::string_view,4> profile_keys={"accurate_dfma","spu_decoder","architecture","abi"};
struct Profile {
  // Unknown/default profiles fail closed. NativeAccess supplies actual values.
  std::array<std::uint64_t,4> values{};
  bool operator==(const Profile&) const=default;
};
struct Choice {std::string factory;std::vector<std::uint64_t> flags;bool operator==(const Choice&) const=default;};
struct Binding {std::string role;Code target=nullptr;Choice choice;};
struct Observed {std::string role;Code target=nullptr;};
struct Birth {Profile profile;std::uint64_t selected_flags=0;std::vector<Binding> roles;std::vector<std::uint32_t> lut_roles;std::vector<Code> lut;};
struct FrozenBoundary {
  std::uint64_t generation=0;
  bool native_lifetimes=false,config_lifetime=false,code_lifetimes=false,all_writers_excluded=false;
  // Independent, read-only lease verifier. It must not initialize/service native state.
  std::function<bool(std::uint64_t)> verify_retained;
};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
std::span<const std::string_view> known_roles();
bool valid_boundary(const FrozenBoundary&,std::string&);
bool seal(const void* owner,const Birth&,const Profile& after,std::string&);
void retire(const void* owner);
void abort_birth(const void* owner,std::string_view);
bool project(const void* owner,const Profile&,std::span<const Observed>,std::span<const Code>,const FrozenBoundary&,State&,std::string&);
bool project_absent(const Profile&,const FrozenBoundary&,State&,std::string&);
// Constructor-only provenance. Final seal is after the derived native table ctor.
void begin_trace(const void* owner,const Profile&);
void selected_flags(const void* owner,std::uint64_t);
void returned(const void* owner,Code,std::string_view,std::span<const std::uint64_t> flags);
void selected(const void* owner,const void* cell,Code);
bool traced_choice(const void* owner,const void* cell,Code,Choice&,std::string&);
Profile trace_profile(const void* owner);
std::size_t traced_count(const void* owner);
std::optional<std::uint64_t> traced_selected_flags(const void* owner);
void finish_trace(const void* owner);
template<class Fn> Fn trace_return(const void* owner,Fn target,std::string_view factory,std::initializer_list<std::uint64_t> flags){
  returned(owner,reinterpret_cast<Code>(target),factory,{flags.begin(),flags.size()});return target;
}
struct NativeAccess {
  static Profile observe_profile(); // Direct config/compile-platform reads only.
  static void begin(const ::spu_interpreter_rt_base&) noexcept;
  static void complete(const ::spu_interpreter_rt&) noexcept;
  static bool capture(const ::spu_interpreter_rt&,const Profile&,const FrozenBoundary&,State&,std::string&);
};
// Definitions are emitted in the actual defining native TU overlay. No FXO get/init.
bool capture(const ::spu_interpreter_rt*,const Profile& current,const FrozenBoundary&,State&,std::string&);
}
