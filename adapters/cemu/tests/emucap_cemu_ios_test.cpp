#include "emucap_cemu_ios.h"
#include <cassert>
#include <future>
#include <thread>
#include <vector>
#include <cstdio>

int main() {
  emucap_cemu_ios::Dispatch dispatch;
  const auto first = dispatch.enqueue(), second = dispatch.enqueue();
  std::promise<void> late_arrived;
  auto arrival = late_arrived.get_future();
  std::vector<int> publications;
  std::thread late([&] {
    late_arrived.set_value(); // worker 2 reaches dispatch before worker 1 exists
    dispatch.acquire(second);
    publications.push_back(2);
    dispatch.release(second);
  });
  arrival.get();
  dispatch.acquire(first);
  publications.push_back(1);
  // Nested work is enqueued while ticket 1 owns guest-visible service work.
  const auto nested = dispatch.enqueue();
  dispatch.release(first);
  late.join();
  dispatch.acquire(nested);
  publications.push_back(3);
  dispatch.release(nested);
  dispatch.wait_quiet();
  assert((publications == std::vector<int>{1, 2, 3}));
  bool rejected = false;
  try { dispatch.acquire(first); } catch (const std::logic_error&) { rejected = true; }
  assert(rejected);
  rejected = false;
  try { dispatch.release(second); } catch (const std::logic_error&) { rejected = true; }
  assert(rejected);
  // A blocked service relinquishes ownership before dependent work can run.
  auto parent = dispatch.enqueue();
  dispatch.acquire(parent);
  auto child = dispatch.enqueue();
  dispatch.release(parent);
  dispatch.acquire(child);
  dispatch.release(child);
  dispatch.wait_quiet();
  std::puts("emucap_cemu_ios_test: FIFO publication, nested work and invalid ownership ok");
}
