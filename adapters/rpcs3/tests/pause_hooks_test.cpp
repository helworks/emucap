// Exercise the same thread-local guards used by the upstream hook sites.
#include "emucap_rpcs3_pause.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <thread>
using namespace emucap_rpcs3;
static void require(bool ok) { if (!ok) { std::fputs("pause hook assertion failed\n", stderr); std::abort(); } }
int main() {
  require(!LogicalWait::active());
  {
    LogicalWait audited;
    require(LogicalWait::active());
    std::thread unrelated([] { require(!LogicalWait::active()); });
    unrelated.join();
    { LogicalWait nested; require(LogicalWait::active()); }
    require(LogicalWait::active());
  }
  require(!LogicalWait::active());
  PauseCoordinator pause;
  std::promise<void> registered, signal, resumed_wait;
  auto notification = signal.get_future();
  std::atomic<int> guest{0};
  std::thread worker([&] {
    ThreadActor actor(&pause, true);
    require(bool(actor));
    {
      // A registered logical wait with no host locks held, not arbitrary I/O.
      SafeWait wait;
      require(bool(wait));
      registered.set_value();
      notification.wait();
      resumed_wait.set_value();
      require(wait.finish());
    }
    guest = 1; // consume signal/write only after regaining run permission
    require(ThreadActor::checkpoint());
  });
  registered.get_future().get();
  auto generation = pause.request_pause();
  require(pause.wait_until_quiescent(generation));
  signal.set_value();
  resumed_wait.get_future().get();
  require(pause.is_quiescent(generation) && guest == 0);
  require(pause.resume(generation));
  worker.join();
  require(guest == 1 && pause.actor_count() == 0);
  {
    ThreadActor disabled(nullptr, false);
    require(bool(disabled) && ThreadActor::checkpoint());
    SafeWait wait;
    require(bool(wait) && wait.finish());
  }
  // Cancellation must release a parked actor without allowing its next mutation.
  PauseCoordinator cancelled;
  std::promise<void> ready, go;
  auto gate=go.get_future();
  std::atomic<bool> permitted{true};
  std::thread pending([&] {
    ThreadActor actor(&cancelled, false);
    ready.set_value();
    gate.wait();
    permitted = ThreadActor::checkpoint();
  });
  ready.get_future().get();
  auto token=cancelled.request_pause();
  go.set_value();
  require(cancelled.wait_until_quiescent(token));
  cancelled.cancel();
  pending.join();
  require(!permitted && cancelled.actor_count() == 0);
  // Like PPU cpu_wait: reservation notifications before the actual state.wait
  // remain active, even though this is an audited logical wait call.
  PauseCoordinator notifications;
  std::promise<void> entered, flush, native_wait, wake;
  auto flush_allowed = flush.get_future();
  auto awakened = wake.get_future();
  std::atomic<int> writes{0};
  std::thread notifier([&] {
    ThreadActor actor(&notifications);
    require(bool(actor));
    LogicalWait audited;
    entered.set_value();
    flush_allowed.wait(); // Not safe: notification work is still pending.
    ++writes;
    SafeWait wait;
    require(bool(wait));
    native_wait.set_value();
    awakened.wait();
    if (wait.finish()) ++writes;
  });
  entered.get_future().get();
  token = notifications.request_pause();
  require(!notifications.is_quiescent(token));
  flush.set_value();
  native_wait.get_future().get();
  require(notifications.wait_until_quiescent(token) && writes == 1);
  notifications.cancel();
  wake.set_value(); // Models the native shutdown wakeup after cancellation.
  notifier.join();
  require(writes == 1 && notifications.actor_count() == 0);
  std::puts("emucap_rpcs3_pause_hooks_test: ok");
}
