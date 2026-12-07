// Development integration; intentionally absent from the active milestone build.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <vector>
#include <string>
#include <utility>
class ppu_thread;
class cpu_thread;
namespace emucap_rpcs3::native_scheduler {
bool enabled();
bool service_cpu_events(cpu_thread&,std::string&);
bool reserve(uint32_t id, int priority);
bool command_ready(uint32_t id);
bool start();
bool publish_run_queue(const std::vector<uint32_t>&);
bool admit(ppu_thread&);
bool instruction(ppu_thread&);
bool wait_timeout(ppu_thread&, uint64_t usec);
bool begin_event_wait(ppu_thread&);
bool begin_join_wait(ppu_thread&, uint32_t target);
bool begin_zombie_wait(ppu_thread&);
bool await_native_wait(uint32_t id);
uint64_t timebase();
uint64_t guest_us();
void retire(uint32_t id);
void cancel();
struct Checkpoint { uint64_t tick; uint64_t actor; uint64_t sequence; };
Checkpoint checkpoint();
std::vector<std::pair<std::string, uint64_t>> semantic_words();
}
