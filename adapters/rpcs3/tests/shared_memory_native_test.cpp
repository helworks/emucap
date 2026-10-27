// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "Emu/Cell/lv2/sys_mmapper.h"
#include "util/vm.hpp"
#include "emucap_rpcs3_shared_memory.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sys/mman.h>
#include <vector>

// Isolated process scaffolding, not replacements for constructors/shm methods.
// Anonymous Linux shm never enters sparse-file cleanup. Unexpected fatal/error
// paths abort instead of fabricating successful native behavior.
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid() { return 1; } }
namespace fmt {
[[noreturn]] void raw_verify_error(std::source_location, const char8_t*, usz) { std::abort(); }
[[noreturn]] void raw_range_error(std::source_location, usz, usz) { std::abort(); }
}
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-noreturn"
namespace fs { bool remove_file(const std::string&) { std::abort(); } }
#pragma clang diagnostic pop

namespace s = emucap_rpcs3::shared_memory;
namespace {
unsigned checks;
bool observing;
uint64_t mappings, unmappings, self_maps;
void check(bool yes, const char* why) {
    ++checks;
    if (!yes) { std::cerr << "FAIL: " << why << '\n'; std::exit(1); }
}
void mapping_guard() {
    if (observing) { std::cerr << "FAIL: native mapping operation during capture\n"; std::abort(); }
}
bool equal(const s::State& a, const s::State& b) { return a.guest_id == b.guest_id && a.words == b.words; }
uint64_t word(const s::State& state, const char* name) {
    for (const auto& field : state.words) if (field.first == name) return field.second;
    std::cerr << "missing field: " << name << '\n'; std::abort();
}
uint64_t hash(const u8* bytes, uint64_t size) {
    uint64_t value = 14695981039346656037ull;
    for (uint64_t i = 0; i < size; ++i) { value ^= bytes[i]; value *= 1099511628211ull; }
    return value;
}

// Register already-existing views and every alias identity BEFORE exclusion.
// A live caller substitutes its pinned guest sudo view here. Pointer equality
// resolves native identity locally; pointers never enter State or the digest.
struct View { const utils::shm* backing; const u8* bytes; uint64_t size; uint32_t guest_id; };
struct Reader {
    std::vector<View> views;
    uint64_t calls = 0, visited = 0;
    bool operator()(const utils::shm& backing, s::BackingState& output, std::string& error) {
        ++calls;
        uint32_t logical_id = 0;
        const u8* bytes = backing.get();
        uint64_t extent = bytes ? backing.size() : 0;
        for (const auto& view : views) {
            if (view.backing != &backing) continue;
            if (!logical_id || view.guest_id < logical_id) logical_id = view.guest_id;
            if (!bytes && view.bytes) { bytes = view.bytes; extent = view.size; }
        }
        if (!logical_id || !bytes || extent != backing.size()) {
            error = "shared backing has no complete existing view or enumerated alias identity";
            return false;
        }
        uint64_t digest = 14695981039346656037ull;
        for (uint64_t i = 0; i < extent; ++i) {
            digest ^= bytes[i]; digest *= 1099511628211ull; ++visited;
        }
        output = {logical_id, extent, digest};
        return true;
    }
};

struct Snapshot {
    uint32_t exists, size, align, system_handle, counter, external_refs;
    uint64_t flags, key;
    bool pshared;
    const lv2_memory_container* container;
    uint32_t container_size, container_id, container_used;
    const std::shared_ptr<utils::shm>* wrapper;
    const utils::shm* backing;
    const u8* get;
    uint64_t backing_size, info;
    uint32_t backing_flags;
    long owners;
    bool operator==(const Snapshot&) const = default;
};
Snapshot snapshot(const lv2_memory& memory) {
    const auto* holder = memory.shm.observe();
    const auto* backing = holder && *holder ? holder->get() : nullptr;
    const auto* ct = memory.ct;
    return {memory.exists.load(), memory.size, memory.align, memory.system_handle,
        memory.counter.load(), memory.external_refs.load(), memory.flags, memory.key, memory.pshared, ct,
        ct ? ct->size : 0, ct ? static_cast<uint32_t>(ct->id) : 0, ct ? ct->used.load() : 0,
        holder, backing, backing ? backing->get() : nullptr, backing ? backing->size() : 0,
        backing ? backing->info : 0, backing ? backing->flags() : 0, holder ? holder->use_count() : 0};
}
bool capture(uint32_t id, const lv2_memory& memory, Reader& reader, s::State& state, std::string& error) {
    const auto before = snapshot(memory);
    const auto maps_before = mappings, unmaps_before = unmappings, self_before = self_maps;
    observing = true;
    const bool ok = s::capture(id, memory, reader, state, error);
    observing = false;
    check(snapshot(memory) == before, "all native fields/wrapper/refcount/get unchanged by capture");
    check(mappings == maps_before && unmappings == unmaps_before && self_maps == self_before,
          "capture never maps, unmaps or calls map_self");
    return ok;
}
void configure(lv2_memory& memory, const std::shared_ptr<utils::shm>& backing) {
    memory.exists = 2; memory.counter = 3; memory.external_refs = 4;
    memory.system_handle = 0x08000100;
    auto owned = backing; // Setup ownership only; capture borrows observe().
    memory.shm = make_single_value(std::move(owned));
}
}

// Linker guards retain the REAL Linux implementation underneath. Setup/cleanup
// may map; any mapping attempt during the observational helper aborts the test.
extern "C" void* __real_mmap(void*, size_t, int, int, int, off_t);
extern "C" int __real_munmap(void*, size_t);
extern "C" void* __wrap_mmap(void* p, size_t n, int prot, int flags, int fd, off_t offset) {
    mapping_guard(); ++mappings; return __real_mmap(p, n, prot, flags, fd, offset);
}
extern "C" int __wrap_munmap(void* p, size_t n) {
    mapping_guard(); ++unmappings; return __real_munmap(p, n);
}
extern "C" u8* real_map_self(utils::shm*, utils::protection)
    asm("__real__ZN5utils3shm8map_selfENS_10protectionE");
extern "C" u8* wrap_map_self(utils::shm* backing, utils::protection prot)
    asm("__wrap__ZN5utils3shm8map_selfENS_10protectionE");
extern "C" u8* wrap_map_self(utils::shm* backing, utils::protection prot) {
    mapping_guard(); ++self_maps; return real_map_self(backing, prot);
}

int main() {
    constexpr uint32_t bytes = 0x20000, id = 0x08000100, alias_id = 0x08000200;
    id_manager::g_id = 0x3f000001;
    lv2_memory_container container(bytes * 4, true), relocated_container(bytes * 4, true);
    container.used = relocated_container.used = bytes;
    lv2_memory memory(bytes, 0x10000, 0x200, SYS_MMAPPER_SYSUTIL_SHM_KEY, true, &container);
    auto backing = std::make_shared<utils::shm>(bytes, 1);
    check(backing->get() == nullptr && backing->size() == bytes, "actual shm constructor starts unmapped with full extent");
    auto* mapped = backing->map_self(); // Setup only.
    check(mapped && mapped != MAP_FAILED && backing->get() == mapped, "real native map_self supplies setup view");
    std::vector<u8> expected(bytes);
    for (uint32_t i = 0; i < bytes; ++i) expected[i] = static_cast<u8>((i * 37u) ^ (i >> 8) ^ 0xa5u);
    std::copy(expected.begin(), expected.end(), mapped);
    backing->info = 7;
    configure(memory, backing);
    Reader reader{{{backing.get(), mapped, bytes, alias_id}, {backing.get(), mapped, bytes, id}}};
    s::State initial, repeat;
    std::string error;
    check(capture(id, memory, reader, initial, error) && error.empty(), "actual native backed lv2_memory captured");
    check(reader.calls == 1 && reader.visited == bytes, "reader visits every byte exactly once");
    check(word(initial, "backing.digest") == hash(expected.data(), expected.size()) &&
          word(initial, "backing.bytes") == bytes && word(initial, "backing.logical_id") == id &&
          word(initial, "backing.flags") == 1 && word(initial, "backing.info") == 7,
          "full native contents and lowest guest alias identity retained");
    check(capture(id, memory, reader, repeat, error) && equal(initial, repeat), "repeat full native capture stable");
    check(std::equal(expected.begin(), expected.end(), mapped), "capture leaves all backing bytes unchanged");

    lv2_memory alias(bytes, 0x10000, 0x200, SYS_MMAPPER_SYSUTIL_SHM_KEY, true, &container);
    configure(alias, backing);
    check(memory.shm.observe() != alias.shm.observe(), "actual alias uses a distinct native holder");
    check(capture(alias_id, alias, reader, repeat, error) && word(repeat, "backing.logical_id") == id &&
          word(repeat, "backing.digest") == word(initial, "backing.digest"), "native aliases share lowest logical backing ID and digest");
    std::reverse(reader.views.begin(), reader.views.end());
    check(capture(id, memory, reader, repeat, error) && equal(initial, repeat), "alias enumeration order does not change projection");

    auto relocated = std::make_shared<utils::shm>(bytes, 1);
    auto* moved = relocated->map_self();
    check(moved && moved != MAP_FAILED && moved != mapped && relocated.get() != backing.get(), "actual relocated native backing has different host addresses");
    std::copy(expected.begin(), expected.end(), moved); relocated->info = 7;
    lv2_memory relocated_memory(bytes, 0x10000, 0x200, SYS_MMAPPER_SYSUTIL_SHM_KEY, true, &relocated_container);
    configure(relocated_memory, relocated);
    Reader moved_reader{{{relocated.get(), moved, bytes, id}}};
    check(capture(id, relocated_memory, moved_reader, repeat, error) && equal(initial, repeat),
          "relocated actual container/holder/shm/view preserves complete projection");
    moved[bytes - 1] ^= 0x80;
    check(capture(id, relocated_memory, moved_reader, repeat, error) && !equal(initial, repeat) &&
          word(repeat, "backing.digest") != word(initial, "backing.digest"), "last byte of full native backing affects digest");
    moved[bytes - 1] ^= 0x80;
    check(capture(id, relocated_memory, moved_reader, repeat, error) && equal(initial, repeat), "restoring last byte restores projection");

    auto hidden = std::make_shared<utils::shm>(bytes, 1);
    hidden->info = 7;
    lv2_memory hidden_memory(bytes, 0x10000, 0x200, SYS_MMAPPER_SYSUTIL_SHM_KEY, true, &container);
    configure(hidden_memory, hidden);
    Reader no_view{{{hidden.get(), nullptr, bytes, id}}};
    repeat = initial;
    check(!capture(id, hidden_memory, no_view, repeat, error) && !error.empty() && equal(initial, repeat) &&
          hidden->get() == nullptr && no_view.visited == 0, "unobservable real native backing fails atomically without mapping");
    // A guest/sudo-style alias can already exist even when shm.get() is null.
    auto* external_alias = hidden->map(nullptr);
    check(external_alias && external_alias != MAP_FAILED && hidden->get() == nullptr,
          "real native external alias leaves shm.get uninitialized");
    std::copy(expected.begin(), expected.end(), external_alias);
    no_view.views[0].bytes = external_alias;
    check(capture(id, hidden_memory, no_view, repeat, error) && equal(initial, repeat) && hidden->get() == nullptr,
          "existing external alias captures full backing without map_self or changing get");
    no_view.views[0].size = bytes - 1;
    repeat = initial;
    check(!capture(id, hidden_memory, no_view, repeat, error) && equal(initial, repeat), "short existing view fails atomically");
    Reader no_identity;
    repeat = initial;
    check(!capture(id, memory, no_identity, repeat, error) && equal(initial, repeat), "mapped view with unknown guest alias identity fails atomically");
    hidden->unmap(external_alias); // Cleanup only.
    check(mappings && unmappings && self_maps == 2, "real native setup mappings executed and guards observed them");
    std::cout << "rpcs3_shared_memory_native: " << checks << " checks PASS; actual Linux shm contents, aliases and nonmutation\n";
}
