// SPDX-License-Identifier: GPL-2.0-or-later
#include "scheduler.h"
#include <iostream>
#include <stdexcept>
using emucap_rpcs3::DeterministicScheduler;
int main() {
  unsigned count = 0;
  auto check = [&](bool ok) { if (!ok) throw std::runtime_error("device clock check " + std::to_string(count)); ++count; };
  DeterministicScheduler core(128);
  check(core.reserve(1) && core.start() && core.enter(1));
  check(core.set_device_event(1, {2, 9, 12}));
  check(core.set_device_event(1, {1, 7, 9}));
  const auto sequence = core.position().sequence;
  check(core.set_device_event(1, {1, 7, 9}) && core.position().sequence == sequence);
  check(core.charge(1) == DeterministicScheduler::Tick::running);
  check(core.prepare_wait(1));
  check(core.position().tick == 9 && core.is_owner(1));
  std::vector<DeterministicScheduler::DeviceEvent> events;
  check(core.drain_device_events(1, events) && events.size() == 1 && events[0].domain == 1 && events[0].id == 7 && events[0].deadline == 9);
  {
    const auto words = core.semantic_words();
    auto field = [&](const char* key) { for (const auto& word : words) if (word.first == key) return word.second; throw std::runtime_error(key); };
    check(field("scheduler.delivering_device_events.count") == 1);
    check(field("scheduler.delivering_device_events.0.domain") == 1 && field("scheduler.delivering_device_events.0.id") == 7);
    check(field("scheduler.delivering_device_events.0.deadline") == 9);
    check(core.cancel_device_event(1, 1, 7));
    const auto retained = core.semantic_words();
    check(std::find(retained.begin(), retained.end(), std::make_pair(std::string("scheduler.delivering_device_events.count"), uint64_t{1})) != retained.end());
  }
  check(core.complete_device_event(1, events[0]));
  bool ready = true;
  check(core.advance_device_wait(1, ready) && !ready && core.position().tick == 12);
  check(core.drain_device_events(1, events) && events.size() == 1 && events[0].id == 9);
  check(core.complete_device_event(1, events[0]));
  check(core.make_runnable(1));
  check(core.advance_device_wait(1, ready) && ready);
  check(core.commit_wait(1) && core.is_owner(1));
  check(core.set_device_event(1, {2, 8, 20}));
  check(core.set_device_event(1, {1, 9, 20}));
  check(core.set_device_event(1, {1, 8, 20}));
  check(core.prepare_wait(1));
  check(core.position().tick == 20);
  check(core.drain_device_events(1, events) && events.size() == 3);
  check(events[0].domain == 1 && events[0].id == 8 && events[1].id == 9 && events[2].domain == 2);
  for (const auto& event : events) check(core.complete_device_event(1, event));
  check(core.set_device_event(1, {1, 8, 21}));
  check(core.cancel_device_event(1, 1, 8));
  check(core.make_runnable(1) && core.commit_wait(1));
  check(core.charge(1) == DeterministicScheduler::Tick::running);
  check(core.drain_device_events(1, events) && events.empty());
  const auto words = core.semantic_words();
  auto field = [&](const char* key) { for (const auto& word : words) if (word.first == key) return word.second; throw std::runtime_error(key); };
  check(field("scheduler.device_events.count") == 0 && field("scheduler.pending_device_events.count") == 0);
  core.cancel();
  check(!core.set_device_event(1, {1, 2, 99}));
  std::cout << "scheduler device clock " << count << " checks PASS\n";
}
