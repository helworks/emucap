// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "native_lv2.h"
#include "native_vm.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/Cell/lv2/sys_memory.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include <atomic>
#include <map>
#include <mutex>
#include <set>

namespace emucap_rpcs3::native_lv2 {
namespace {
std::atomic<Getter> globals_getter{nullptr}, local_getter{nullptr};
struct Local { Words words; std::string error; };
std::mutex local_mutex;
std::map<uint32_t, Local> locals;
template<class T>
bool capture_id_map(const std::string& family, Words& words, std::string& error) {
  const auto prefix = "idm." + family + ".";
  const bool present = g_fxo->is_init<id_manager::id_map<T>>();
  words.emplace_back(prefix + "present", present);
  if (!present) return true;
  const auto& map = g_fxo->get<id_manager::id_map<T>>();
  if (map.highest_index > map.vec_keys.size()) { error = "IDM allocator cursor exceeds capacity: " + family; return false; }
  words.emplace_back(prefix + "highest_index", map.highest_index);
  words.emplace_back(prefix + "capacity", map.vec_keys.size());
  std::map<const void*, uint32_t> aliases;
  for (size_t i = 0; i < map.vec_keys.size(); ++i) {
    if (const auto* pointer = map.vec_data[i].observe()) {
      const auto id = map.vec_keys[i].value();
      const auto found = aliases.emplace(pointer, id);
      if (!found.second) found.first->second = std::min(found.first->second, id);
    }
  }
  // Freed entries retain ID generation bits used by allocate_id. Preserve all
  // typed keys, not just the current objects, and never serialize host pointers.
  for (size_t i = 0; i < map.vec_keys.size(); ++i) {
    const auto key = prefix + "slot." + std::to_string(i) + ".";
    words.emplace_back(key + "value", map.vec_keys[i].value());
    words.emplace_back(key + "type", map.vec_keys[i].type());
    words.emplace_back(key + "present", map.vec_data[i].observe() != nullptr);
    const auto* pointer = map.vec_data[i].observe();
    words.emplace_back(key + "alias_id", pointer ? aliases.at(pointer) : 0);
    words.emplace_back(key + "private_copy_present", map.private_copy[i].get() != nullptr);
    if (map.private_copy[i]) { error = "native IDM deserialization copy is outside restart profile: " + family; return false; }
  }
  return true;
}
void ensure_getters() {
  if (!globals_getter.load(std::memory_order_acquire) || !local_getter.load(std::memory_order_acquire))
    (void)lv2_obj::get_running_ppu(0);
}
}
void References::add(const cpu_thread& native) {
  for (const auto& entry : entries_) if (entry.cpu == &native) return;
  entries_.push_back({&native, &native.state, native.id, native.get_class() == thread_class::ppu});
}
void References::load() const {
  if (loaded_) return;
  auto fill = [&] {
    auto append = [&](u32, cpu_thread& native) {
      bool present = false;
      for (const auto& entry : entries_) present |= entry.cpu == &native;
      if (!present) entries_.push_back({&native, &native.state, native.id, native.get_class() == thread_class::ppu});
    };
    if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>()) idm::select<named_thread<ppu_thread>>(append, idm::unlocked);
    if (g_fxo->is_init<id_manager::id_map<named_thread<spu_thread>>>()) idm::select<named_thread<spu_thread>>(append, idm::unlocked);
  };
  if (locked_) fill();
  else { reader_lock lock(id_manager::g_mutex); fill(); }
  loaded_ = true;
}
bool References::cpu(const void* pointer, uint32_t& id, bool require_ppu, std::string& error) const {
  if (!pointer) { id = 0; return true; }
  load();
  for (const auto& entry : entries_) {
    if (entry.cpu == pointer && (!require_ppu || entry.ppu)) { id = entry.id; return true; }
  }
  error = "LV2 scheduler references an unpinned or unsupported CPU"; return false;
}
bool References::notification(const void* pointer, uint32_t& kind, uint32_t& id, std::string& error) const {
  load();
  for (const auto& entry : entries_) if (entry.state == pointer) { kind = 1; id = entry.id; return true; }
  if (native_vm::reservation_notification(pointer, id)) { kind = 2; return true; }
  error = "LV2 has an unresolved deferred native notification"; return false;
}
void install(Getter globals, Getter local) {
  globals_getter.store(globals, std::memory_order_release);
  local_getter.store(local, std::memory_order_release);
}
void reserve(uint32_t id) {
  // Before the native child exists its TLS has the language-defined empty
  // initial state. Record that logical state, not host entry/binding timing.
  // This is metadata only; quiescence still requires its own ThreadActor park.
  Local state;
  state.words = {{"to_awake.count", 0}, {"to_notify.count", 0}, {"postpone_notify_barrier", 0}};
  std::lock_guard<std::mutex> lock(local_mutex);
  locals.emplace(id, std::move(state));
}
void publish_local(ppu_thread& ppu) {
  ensure_getters();
  Local state;
  References refs;
  refs.add(ppu);
  if (const auto getter = local_getter.load(std::memory_order_acquire)) {
    if (!getter(refs, state.words, state.error) && state.error.empty()) state.error = "LV2 native TLS projection failed";
  }
  else state.error = "LV2 native TLS projector is unavailable";
  std::lock_guard<std::mutex> lock(local_mutex);
  locals[ppu.id] = std::move(state);
}
void retire(uint32_t id) { std::lock_guard<std::mutex> lock(local_mutex); locals.erase(id); }
bool capture(Words& output, std::string& error) {
  ensure_getters();
  const auto getter = globals_getter.load(std::memory_order_acquire);
  if (!getter) { error = "LV2 native global projector is unavailable"; return false; }
  References refs(true);
  Words words;
  if (!getter(refs, words, error)) return false;
  if (!capture_id_map<lv2_obj>("lv2", words, error) ||
      !capture_id_map<named_thread<ppu_thread>>("ppu", words, error) ||
      !capture_id_map<ppu_thread>("ppu_base", words, error) ||
      !capture_id_map<named_thread<spu_thread>>("spu", words, error) ||
      !capture_id_map<lv2_memory_container>("memory_container", words, error)) return false;
  std::set<uint32_t> present;
  if (g_fxo->is_init<id_manager::id_map<named_thread<ppu_thread>>>())
    idm::select<named_thread<ppu_thread>>([&](u32 id, ppu_thread&) { present.insert(id); }, idm::unlocked);
  words.emplace_back("native_lv2.locals.count", present.size());
  std::lock_guard<std::mutex> lock(local_mutex);
  for (auto id : present) {
    const auto prefix = "native_lv2.local." + std::to_string(id) + ".";
    const auto found = locals.find(id);
    if (found == locals.end()) {
      error = "PPU has no reserved or acknowledged native TLS snapshot: " + std::to_string(id); return false;
    }
    if (!found->second.error.empty()) { error = found->second.error; return false; }
    words.emplace_back(prefix + "words", found->second.words.size());
    for (const auto& word : found->second.words) words.emplace_back(prefix + word.first, word.second);
  }
  output = std::move(words); error.clear(); return true;
}
}
