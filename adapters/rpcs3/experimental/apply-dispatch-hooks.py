"""Const PPU dispatch/name readers, in the already layered temporary TUs only."""
from pathlib import Path
import sys

root = Path(sys.argv[1]).resolve()
assert root.is_relative_to(Path('/tmp'))

def inject(relative, anchor, body):
    path = root / relative
    text = path.read_text()
    if body in text:
        return
    if anchor is None:
        path.write_text(text + body)
    else:
        assert text.count(anchor) == 1, (relative, anchor)
        path.write_text(text.replace(anchor, body + anchor))

# ppu_patch.h declares default arguments for the five-argument branch helper;
# PPUThread.cpp defines three legacy overloads. Include only AFTER native call
# sites have been parsed, so observer inclusion cannot change overload lookup.
inject('rpcs3/Emu/Cell/PPUThread.cpp', None, r'''
#include "native_ppu.h"
#include "Utilities/ppu_patch.h"
namespace emucap_rpcs3::native_ppu {
bool capture_dispatch(const std::function<bool()>& frozen, dispatch::Words& output, std::string& error) {
  if (!frozen || !frozen() || g_cfg.core.ppu_decoder != ppu_decoder_type::_static) {
    error = "PPU dispatch requires static interpreter and shared frozen generation"; return false;
  }
  dispatch::View view;
  view.toc_present = g_fxo->is_init<ppu_toc_manager>();
  if (view.toc_present) {
    auto& manager = g_fxo->get<ppu_toc_manager>();
    std::unique_lock lock(manager.mutex, std::try_to_lock);
    if (!lock) { error = "PPU TOC writer lock remains held"; return false; }
    for (const auto& entry : manager.toc_map)
      view.toc.emplace_back(entry.first, atomic_storage<u32>::load(entry.second));
  }
  view.far_present = g_fxo->is_init<ppu_far_jumps_t>();
  if (view.far_present) {
    auto& manager = g_fxo->get<ppu_far_jumps_t>();
    std::unique_lock lock(manager.mutex, std::try_to_lock);
    if (!lock) { error = "PPU far-jump writer lock remains held"; return false; }
    view.range_begin = manager.vals_range.first; view.range_end = manager.vals_range.second;
    for (const auto& entry : manager.vals) {
      const auto& value = entry.second;
      view.jumps.push_back({entry.first, value.target, value.link, value.with_toc, value.module_name, !!value.func});
    }
  }
  view.patches_present = g_fxo->is_init<ppu_patch_block_registry_t>();
  if (view.patches_present) {
    const auto& patches = g_fxo->get<ppu_patch_block_registry_t>().block_addresses;
    view.patches.assign(patches.begin(), patches.end());
  }
  view.functions_present = g_fxo->is_init<ppu_function_manager>();
  if (view.functions_present) {
    view.function_base = g_fxo->get<ppu_function_manager>().addr;
    // The private add_function is called by register_function only during
    // process global initialization (PPUFunction.h). No guest mutation path.
    // Static callable identities are bound to this executable, not ASLR bits.
    view.function_count = ppu_function_manager::get().size();
  }
  if (!frozen()) { error = "PPU dispatch frozen generation was cancelled"; return false; }
  return dispatch::project(std::move(view), output, error);
}
}

''')

inject('rpcs3/Emu/Cell/PPUModule.cpp', 'const char* get_prx_name_by_cia(u32 addr)\n', r'''
namespace emucap_rpcs3::native_prx {
bool capture_names(const std::function<bool()>& frozen, std::vector<std::pair<std::string, uint64_t>>& output, std::string& error) {
  if (!frozen || !frozen()) { error = "PRX names require shared frozen generation"; return false; }
  std::vector<std::pair<std::string, uint64_t>> words;
  auto w = [&](std::string key, uint64_t value) { words.emplace_back(std::move(key), value); };
  const bool present = g_fxo->is_init<prx_names_table>();
  w("present", present);
  if (present) {
    auto& table = g_fxo->get<prx_names_table>();
    std::unique_lock lock(table.mutex, std::try_to_lock);
    if (!lock) { error = "PRX names writer lock remains held"; return false; }
    std::vector<const char*> identities;
    w("registered.count", table.registered.size());
    for (const auto& name : table.registered) {
      const auto prefix = "registered." + std::to_string(identities.size());
      identities.push_back(name.c_str()); w(prefix + ".size", name.size());
      for (size_t i = 0; i < name.size(); ++i) w(prefix + "." + std::to_string(i), static_cast<uint8_t>(name[i]));
    }
    w("lut.size", std::size(table.lut));
    for (size_t i = 0; i < std::size(table.lut); ++i) {
      const auto* ptr = table.lut[i].load();
      uint64_t identity = 0;
      if (ptr) {
        const auto found = std::find(identities.begin(), identities.end(), ptr);
        if (found == identities.end()) { error = "PRX lookup references unknown registered string"; return false; }
        identity = 1 + (found - identities.begin());
      }
      w("lut." + std::to_string(i), identity);
    }
  }
  if (!frozen()) { error = "PRX names frozen generation was cancelled"; return false; }
  output = std::move(words); error.clear(); return true;
}
}

''')
print('PPU dispatch and PRX-name const readers:', root)

# Native worker metadata is observed in its defining TU; no type/layout change.
inject('rpcs3/Emu/Cell/lv2/sys_timer.cpp', None, r'''
namespace emucap_rpcs3::native_timers {
bool worker_finished() {
  return worker_observed() && g_fxo->is_init<named_thread<lv2_timer_thread>>() &&
    static_cast<thread_state>(g_fxo->get<named_thread<lv2_timer_thread>>()) == thread_state::finished;
}
bool capture_worker(const std::function<bool()>& frozen, const Resolve& resolve, Words& output, std::string& error) {
  if (!frozen || !frozen() || !worker_finished()) {
    error = "native timer observer requires finished private worker and shared frozen lease"; return false;
  }
  auto& worker = g_fxo->get<named_thread<lv2_timer_thread>>();
  std::unique_lock lock(worker.mutex, std::try_to_lock);
  if (!lock) { error = "native timer worker table still has a writer"; return false; }
  Words words{{"schema", 0x54494d4552000001ull}, {"worker.present", 1}, {"timers.count", worker.timers.size()}};
  size_t i = 0;
  for (const auto& timer : worker.timers) {
    if (!timer || !resolve) {error = "native timer table contains unknown reference"; return false;}
    const auto id = resolve(timer.get());
    if (!id) {error = "native timer table retains a timer outside pinned IDM inventory"; return false;}
    words.emplace_back("timer." + std::to_string(i++), *id);
  }
  if (!frozen()) {error = "native timer worker lease cancelled"; return false;}
  output = std::move(words); error.clear(); return true;
}
}
''')
