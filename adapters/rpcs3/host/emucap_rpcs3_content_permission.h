// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace psf {class entry;}
namespace stx {class init_mutex;}
namespace emucap_rpcs3::content_permission {
using Words=std::vector<std::pair<std::string,std::uint64_t>>;
enum class Presence : std::uint32_t {unknown,fxo_uninitialized,absent,present};
enum class InitPhase : std::uint32_t {unknown,uninitialized,initialized,busy};
enum class Work : std::uint32_t {unknown,idle,pending,detached};
enum class PathRole : std::uint32_t {unknown,directory,temporary};
enum class Backing : std::uint32_t {unknown,known_absent,materialized};
struct PsfEntry {
    std::string key;
    std::uint16_t type=0;
    std::uint32_t max_size=0,integer=0;
    std::string bytes; // All native stored bytes, including NULs/beyond max size.
    bool operator==(const PsfEntry&) const=default;
};
struct View {
    Presence presence=Presence::unknown;
    std::string dir,temp; // DIR guest bytes always emitted; TEMP host input only to resolver.
    InitPhase init=InitPhase::unknown;
    std::vector<PsfEntry> sfo;
    std::uint32_t can_create=0,mode=0;
    bool exists=false;
    bool operator==(const View&) const=default;
};
struct FrozenBoundary {
    std::uint64_t generation=0;
    bool all_writers_excluded=false,fxo_lifetimes=false,vfs_lifetimes=false,loader_ui_producer_lifetimes=false;
};
// Required even for absence: prove no queued/in-flight/detached loader, VFS,
// UI or callback work and retain actual producer/FXO/VFS/config lifetimes.
// Unknown is not idle. Neither callback may service work or perform file I/O.
using VerifyDependencies=std::function<Work(std::uint64_t,std::string&)>;
struct PathProof {
    PathRole role=PathRole::unknown;
    std::uint64_t logical_id=0;
    std::string guest_path;
    Backing backing=Backing::unknown;
    std::uint64_t entry_count=0,byte_count=0;
    std::array<std::uint8_t,32> tree_sha256{};
};
// Lookup ONLY an exact registered logical/VFS mapping and its immutable,
// complete directory-tree/metadata/file-byte witness, prepared before freeze.
// Preserve all guest path semantics, including native generated temp names.
// No basename/strip-prefix/host-path hash; unknown/default must return false.
// Both nonempty dir and temp require proofs; known absence is explicitly typed.
// A proof never substitutes for literal DIR bytes. Only TEMP host spelling is
// replaced by its registered logical/guest identity in the canonical output.
using ResolveRegisteredPath=std::function<bool(std::uint64_t,PathRole,std::string_view,PathProof&,std::string&)>;
struct State {Words words;bool operator==(const State&) const=default;};
struct NativeAccess {
    static InitPhase mutex(const stx::init_mutex&);
    static PsfEntry entry(const std::string&,const psf::entry&);
#ifdef EMUCAP_CONTENT_PERMISSION_TEST
    static void test_entry(psf::entry&,unsigned,std::uint32_t);
#endif
};
using Reader=bool(*)(View&,std::string&);
void register_reader(Reader);
bool project(const View&,const FrozenBoundary&,const VerifyDependencies&,const ResolveRegisteredPath&,State&,std::string&);
// Requires actual emucap_rpcs3_pause_coordinator and generation. Direct pointer/
// quiescence checks bracket EVERY callback and final publication; caller keeps
// all listed leases throughout. No native construction/lock/service/serializer.
bool capture(const FrozenBoundary&,const VerifyDependencies&,const ResolveRegisteredPath&,State&,std::string&);
}
