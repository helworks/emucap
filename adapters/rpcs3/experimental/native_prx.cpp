// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_prx.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include "Emu/Memory/vm.h"
#include "Emu/IdManager.h"
#include "Emu/VFS.h"
#include <map>
#include <mutex>
#include <set>
namespace emucap_rpcs3::native_prx {
namespace {
std::mutex catalog_mutex;
linkage::References catalog_refs;
std::string catalog_error;
bool catalog_ready = false;
bool fail(std::string& error, const char* message) { error = message; return false; }
}
void remember_catalog(linkage::References refs, std::string error) {
  std::lock_guard<std::mutex> lock(catalog_mutex);
  catalog_refs = std::move(refs); catalog_error = std::move(error); catalog_ready = true;
}
bool catalog(linkage::References& refs, std::string& error) {
  std::lock_guard<std::mutex> lock(catalog_mutex);
  if (!catalog_ready) { error = "compiled PPU catalog has not reached native initialization"; return false; }
  if (!catalog_error.empty()) { error = catalog_error; return false; }
  refs = catalog_refs; error.clear(); return true;
}
bool capture(const std::function<bool()>& frozen, Captured& output, std::string& error) {
  if (!frozen || !frozen()) return fail(error, "PRX capture requires frozen generation");
  std::map<uint32_t, const lv2_prx*> modules;
  if (g_fxo->is_init<id_manager::id_map<lv2_obj>>())
    idm::select<lv2_obj, lv2_prx>([&](u32 id, lv2_prx& module) { modules.emplace(id, &module); }, idm::unlocked);
  Captured result;
  prx::References refs;
  // Main is an FXO, not an IDM PRX. Its canonical metadata role is explicitly
  // separate from guest PRX IDs; the reserved role also resolves parent links.
  constexpr uint32_t main_role = UINT32_MAX;
  std::vector<std::pair<uint32_t, const ppu_module<lv2_obj>*>> metadata;
  for (const auto& entry : modules) metadata.emplace_back(entry.first, entry.second);
  const auto* main = g_fxo->is_init<main_ppu_module<lv2_obj>>() ? &g_fxo->get<main_ppu_module<lv2_obj>>() : nullptr;
  if (main) metadata.emplace_back(main_role, main);
  for (const auto& entry : metadata)
    if (!refs.add_module(entry.first, *entry.second, error)) return false;
  for (const auto& entry : metadata) {
    const auto& module = *entry.second;
    if (!module.path.empty()) {
      const auto guest = vfs::retrieve(module.path);
      if (guest.empty() || guest.front() != '/' || !refs.add_path(module.path, "vfs:" + guest, error))
        return fail(error, "PRX path has no verified native guest VFS mapping");
    }
    std::set<const void*> allocated;
    for (const auto& allocation : module.allocations) if (allocation) allocated.insert(allocation.get());
    auto register_segment = [&](const ppu_segment& segment) {
      if (!segment.ptr) return true;
      const uint64_t end = uint64_t(segment.addr) + segment.size;
      if (end > (uint64_t{1} << 32)) return fail(error, "PRX segment wraps guest VM");
      const bool guest_alias = segment.ptr == vm::g_base_addr + segment.addr || segment.ptr == vm::g_sudo_addr + segment.addr;
      if (guest_alias) {
        for (uint64_t address = segment.addr; address < end; address = (address & ~uint64_t{4095}) + 4096)
          if (!vm::get_addr_flags(static_cast<uint32_t>(address)).first) return fail(error, "PRX guest backing contains unallocated pages");
      } else if (!allocated.count(segment.ptr)) return fail(error, "PRX backing is neither a VM alias nor its pinned allocation");
      if (!refs.add_memory(segment.ptr, segment.addr, segment.size, error)) return false;
      if (!guest_alias) {
        // Private analysis backing is outside allocated guest RAM. Preserve its
        // entire logical segment too, rather than aliasing it to unrelated RAM.
        uint64_t digest = 14695981039346656037ull;
        const auto* bytes = static_cast<const uint8_t*>(segment.ptr);
        for (uint64_t i = 0; i < segment.size; ++i) {
          if (!(i & 4095) && !frozen()) return fail(error, "PRX backing capture cancelled");
          digest ^= bytes[i]; digest *= 1099511628211ull;
        }
        result.extra_segment_bytes += segment.size;
        result.linkage.words.emplace_back("private_segment.module", entry.first);
        result.linkage.words.emplace_back("private_segment.address", segment.addr);
        result.linkage.words.emplace_back("private_segment.bytes", segment.size);
        result.linkage.words.emplace_back("private_segment.digest", digest);
      }
      return true;
    };
    for (const auto& segment : module.segs) if (!register_segment(segment)) return false;
    for (const auto& section : module.secs) if (!register_segment(section)) return false;
  }
  linkage::State linked;
  if (!capture_linkage(refs, linked, error)) return false;
  result.linkage.words.insert(result.linkage.words.end(), linked.words.begin(), linked.words.end());
  for (const auto& entry : modules) {
    prx::State state;
    if (!prx::capture(entry.first, *entry.second, refs, state, error)) return false;
    result.modules.push_back(std::move(state));
  }
  if (main) {
    main_module::State state;
    if (!main_module::capture(*main, refs, state, error)) return false;
    result.main = std::move(state);
  }
  if (!prx::canonicalize(result.modules, error) || !frozen()) return false;
  output = std::move(result); error.clear(); return true;
}
}
