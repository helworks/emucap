// Compile the actual pinned, hook-applied exit loop; emulate only native wait/PPU plumbing.
#include "emucap_rpcs3_pause.h"
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
using namespace emucap_rpcs3;
static void require(bool ok, const char* reason) {
  if (!ok) { std::fprintf(stderr, "zombie regression: %s\n", reason); std::_Exit(1); }
}
enum class ppu_join_status { joinable, zombie, exited };
enum class cpu_flag { again };
struct Joiner {
  std::atomic<ppu_join_status> value{ppu_join_status::zombie};
  bool operator==(ppu_join_status s) const { return value.load() == s; }
  bool operator!=(ppu_join_status s) const { return !(*this == s); }
  bool compare_and_swap_test(ppu_join_status old, ppu_join_status next) {
    return value.compare_exchange_strong(old, next);
  }
};
struct NativeWait {
  std::mutex mutex;
  std::condition_variable cv;
  unsigned entered = 0, returned = 0, permits = 0;
  void wait() {
    std::unique_lock<std::mutex> lock(mutex);
    ++entered; cv.notify_all();
    cv.wait(lock, [&] { return permits != 0; });
    --permits; ++returned; cv.notify_all();
  }
  void reached(unsigned count, bool returning = false) {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return (returning ? returned : entered) >= count; });
  }
  void wake() {
    std::lock_guard<std::mutex> lock(mutex);
    ++permits; cv.notify_all();
  }
};
static NativeWait* native_wait;
namespace thread_ctrl {
static void wait_on(Joiner&, ppu_join_status) { native_wait->wait(); }
}
struct Ppu {
  Joiner joiner;
  bool stopped = false;
  struct Flags {
    unsigned again = 0;
    void operator+=(cpu_flag) { ++again; }
  } state;
  std::atomic<unsigned> cleanup{0};
  bool is_stopped() const { return stopped; }
};
static void ppu_thread_exit(Ppu& ppu, int, void*, void*) { ++ppu.cleanup; }
#include "zombie_hook.inc"

static void pause_wakeup_resume_join() {
  PauseCoordinator pause;
  Ppu ppu;
  NativeWait wait;
  native_wait = &wait;
  std::thread worker([&] {
    ThreadActor actor(&pause);
    require(bool(actor), "actor registration");
    actual_zombie_exit(ppu);
  });
  wait.reached(1);
  const auto token = pause.request_pause();
  require(pause.is_quiescent(token), "native zombie wait must acknowledge pause");
  // Even a completed join notification cannot allow guest cleanup while frozen.
  ppu.joiner.value = ppu_join_status::exited;
  wait.wake();
  wait.reached(1, true);
  require(pause.is_quiescent(token) && ppu.cleanup == 0,
          "wake must reacquire permission before consuming join result/cleanup");
  require(pause.resume(token), "resume generation");
  worker.join();
  require(ppu.cleanup == 1 && pause.actor_count() == 0, "resume must complete exit");
}

static void spurious_wakeup_and_cancel() {
  PauseCoordinator pause;
  Ppu ppu;
  NativeWait wait;
  native_wait = &wait;
  std::thread worker([&] {
    ThreadActor actor(&pause);
    actual_zombie_exit(ppu);
  });
  wait.reached(1);
  auto token = pause.request_pause();
  require(pause.is_quiescent(token), "first zombie sleep quiescence");
  wait.wake(); // No joiner change: notify is not a completed join.
  wait.reached(1, true);
  require(pause.is_quiescent(token) && ppu.cleanup == 0, "spurious wake frozen");
  require(pause.resume(token), "spurious wake resume");
  wait.reached(2);
  token = pause.request_pause();
  require(pause.is_quiescent(token), "zombie must sleep safely again");
  pause.cancel();
  wait.wake(); // Upstream Kill supplies the native abort/notification after cancel.
  worker.join();
  require(ppu.cleanup == 0 && pause.actor_count() == 0, "cancel prohibits cleanup");
  require(!pause.is_quiescent(token), "cancel invalidates acknowledgement");
}

static void checkpoint_before_result() {
  PauseCoordinator pause;
  Ppu ppu;
  ppu.joiner.value = ppu_join_status::exited;
  std::mutex mutex;
  std::condition_variable cv;
  bool registered = false, enter = false;
  std::thread worker([&] {
    ThreadActor actor(&pause);
    {
      std::unique_lock<std::mutex> lock(mutex);
      registered = true; cv.notify_all();
      cv.wait(lock, [&] { return enter; });
    }
    actual_zombie_exit(ppu);
  });
  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return registered; });
  }
  const auto token = pause.request_pause();
  {
    std::lock_guard<std::mutex> lock(mutex);
    enter = true; cv.notify_all();
  }
  require(pause.wait_until_quiescent(token), "result checkpoint quiescence");
  require(ppu.cleanup == 0, "checkpoint must precede first join-result inspection");
  require(pause.resume(token), "result checkpoint resume");
  worker.join();
  require(ppu.cleanup == 1, "completed join result consumed after resume");
}

int main() {
  pause_wakeup_resume_join();
  spurious_wakeup_and_cancel();
  checkpoint_before_result();
  // Unmanaged upstream stopped path retains its original abort/again behavior.
  Ppu stopped;
  stopped.stopped = true;
  actual_zombie_exit(stopped);
  require(stopped.joiner == ppu_join_status::joinable && stopped.state.again == 1 &&
          stopped.cleanup == 0, "upstream stopped zombie path preserved");
  std::puts("rpcs3 zombie actual-hook regression: 4 cases passed");
}
