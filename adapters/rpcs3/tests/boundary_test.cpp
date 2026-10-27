// SPDX-License-Identifier: GPL-2.0-or-later
#include "boundary_queue.h"
#include <future>
#include <iostream>
#include <stdexcept>
#include <vector>
using emucap_rpcs3::BoundaryQueue;
static void check(bool value, const char* text) { if (!value) throw std::runtime_error(text); }
int main() {
  try {
    BoundaryQueue queue;
    const BoundaryQueue::Position expected{17, 3, 29};
    BoundaryQueue::Position actual{};
    std::string error;
    std::vector<int> order;
    std::shared_ptr<BoundaryQueue::Ticket> nested;
    auto first = queue.enqueue([&](auto p, auto&) {
      check(p.tick == 17 && p.actor == 3 && p.sequence == 29, "callback position");
      order.push_back(1);
      nested = queue.enqueue([&](auto, auto&) { order.push_back(3); return true; });
      return true;
    });
    auto second = queue.enqueue([&](auto, auto& e) { order.push_back(2); e = "guest operation rejected"; return false; });
    check(!first->finished(), "queued ticket prematurely completed");
    check(queue.execute(expected, error), "boundary execution rejected");
    check(order == std::vector<int>({1, 2}), "FIFO batch and reentrant enqueue");
    check(first->wait(actual, error) && actual.tick == expected.tick && actual.actor == expected.actor && actual.sequence == expected.sequence, "acknowledged position");
    check(!second->wait(actual, error) && error == "guest operation rejected", "operation error preserved");
    check(!nested->finished(), "new request executed in previous batch");
    check(queue.execute(expected, error) && nested->wait(actual, error), "next batch");
    check(order == std::vector<int>({1, 2, 3}), "reentrant operation order");

    auto throwing = queue.enqueue([](auto, auto&) -> bool { throw std::runtime_error("callback exception"); });
    check(queue.execute(expected, error), "exception terminated controller");
    check(!throwing->wait(actual, error) && error == "callback exception", "exception failed ticket");
    auto cancelled = queue.enqueue([](auto, auto&) { throw std::runtime_error("cancelled callback ran"); return true; });
    queue.cancel();
    check(cancelled->finished() && !cancelled->wait(actual, error), "cancel wakes queued service");
    auto late = queue.enqueue([](auto, auto&) { return true; });
    check(late->finished() && !late->wait(actual, error), "enqueue after cancellation");

    BoundaryQueue running;
    std::promise<void> entered, release;
    auto proceed = release.get_future();
    auto active = running.enqueue([&](auto, auto&) { entered.set_value(); proceed.get(); return true; });
    auto worker = std::async(std::launch::async, [&] { std::string e; return running.execute(expected, e); });
    entered.get_future().get();
    running.cancel();
    check(!active->finished(), "cancellation released ticket before callback unwound");
    release.set_value();
    check(worker.get(), "cancelled callback failed queue executor");
    check(!active->wait(actual, error), "running cancellation reported success");
    std::cout << "rpcs3 boundary queue: native-owner FIFO/cancellation tests passed\n";
    return 0;
  } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
