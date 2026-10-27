// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
struct ppu_interpreter_rt;
struct ppu_interpreter_rt_base;
namespace emucap_rpcs3::ppu_interpreter_state {
using Code=void(*)(); // Opaque function identity; equality lookup only, NEVER called or serialized.
inline constexpr std::size_t role_count=539,lut_count=131072;
enum class Kind:std::uint8_t {unknown,null_role,cpp,debug_cpp,asmjit};
struct Choice {Kind kind=Kind::unknown;std::uint64_t flags=0;std::string factory;bool operator==(const Choice&) const=default;};
inline constexpr std::array<std::string_view,16> profile_keys={
  "sat","nj","daz_ftz","vnan","fix_vnan","fpcc","dfma","debug","history",
  "reservation_bound","external_debugger","debugger_present","arch","host_features","abi","decoder"};
struct Profile {std::array<std::uint64_t,profile_keys.size()> values{};bool operator==(const Profile&) const=default;};
struct Binding {std::string role;Code target=nullptr;Choice choice;};
struct Observed {std::string role;Code target=nullptr;};
struct Birth {Profile profile;std::uint64_t selected_flags=0;std::vector<Binding> roles;std::vector<std::uint32_t> lut_roles;std::vector<Code> lut;};
struct FrozenBoundary {std::uint64_t generation=0;bool all_writers_excluded=false;};
struct State {std::vector<std::pair<std::string,std::uint64_t>> words;bool operator==(const State&) const=default;};
std::span<const std::string_view> known_roles();
bool valid_boundary(const FrozenBoundary&,std::string&);
bool seal(const void* owner,const Birth&,const Profile& after,std::string&);
void retire(const void* owner);
bool project(const void* owner,const Profile& current,std::span<const Observed>,std::span<const Code>,const FrozenBoundary&,State&,std::string&);
// Factory metadata is provisional until seal() after the real derived RT ctor.
void begin_trace(const void* owner,const Profile&);
Code returned(Code,Kind,std::uint64_t flags,std::string_view factory);
void selected(const void* owner,const void* cell,Code);
bool traced_choice(const void* owner,const void* cell,Code,Choice&,std::string&);
Profile trace_profile(const void* owner);
std::size_t traced_count(const void* owner);
void finish_trace(const void* owner);
void abort_birth(const void* owner,std::string_view error);
std::uint64_t expected_selected(const Profile&);
void selected_flags(const void* owner,std::uint64_t);
std::optional<std::uint64_t> traced_selected_flags(const void* owner);
bool debugger_seen(bool);
template<class Fn> Fn trace_return(Fn fn,Kind kind,std::uint64_t flags,std::string_view factory) {
  returned(reinterpret_cast<Code>(fn),kind,flags,factory);return fn;
}
struct NativeAccess {
  static Profile observe_profile(); // OUTSIDE capture: may inspect host capabilities/debugger.
  static void begin(const ::ppu_interpreter_rt_base&) noexcept;
  static void complete(const ::ppu_interpreter_rt&) noexcept;
  static bool capture(const ::ppu_interpreter_rt&,const Profile& externally_observed_current,const FrozenBoundary&,State&,std::string&);
};
// Native profile observer registration stores ONLY a function pointer at EOF.
using ProfileObserver=Profile(*)();
void register_profile_observer(ProfileObserver);
bool observe_profile_outside_capture(Profile&,std::string&);
// Current host/debugger inputs must be independently observed under the lease;
// capture performs no decoder, factory, constructor, OS or native service call.
bool capture(const ::ppu_interpreter_rt*,const Profile& current,const FrozenBoundary&,State&,std::string&);
}
