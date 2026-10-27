#include "emucap_vita_scheduler.h"
#include <cassert>
#include <future>
#include <vector>
using emucap_vita::Scheduler;
int main() {
    // Enrollment happens before host workers are launched. Host arrival cannot choose order.
    Scheduler s(true);
    s.ready(20, 100); s.ready(10, 100); s.ready(30, 40);
    std::vector<int> order;
    auto worker = [&](int id) {
        s.enter(id);
        order.push_back(id);
        s.retire(id);
        s.leave(id);
    };
    auto low = std::async(std::launch::async, worker, 20);
    auto tie = std::async(std::launch::async, worker, 10);
    auto high = std::async(std::launch::async, worker, 30);
    low.get(); tie.get(); high.get();
    assert((order == std::vector<int>{30,10,20}));
    // A nested callback retains ownership; a blocking HLE releases all nesting levels.
    s.ready(1,100); s.enter(1); s.enter(1);
    s.ready(2,100);
    auto saved = s.block(1, 50);
    assert(saved == 2);
    auto other = std::async(std::launch::async, [&] {
        s.enter(2); s.add_ticks(333 * 50); s.retire(2); s.leave(2);
    });
    s.restore(1,saved);
    assert(s.now_us() == 50);
    assert(s.expired(1));
    other.get();
    s.retire(1); s.leave(1); s.leave(1);
    // With no runnable work, only virtual time reaches the next guest deadline.
    s.ready(3,100); s.enter(3);
    saved = s.block(3,80);
    s.restore(3,saved);
    assert(s.now_us()==80);
    s.retire(3); s.leave(3);
    // A real wake beats its deadline and preserves the virtual clock.
    s.ready(4,100); s.enter(4); saved=s.block(4,1000);
    s.wake(4); s.restore(4,saved);
    assert(!s.expired(4)); assert(s.now_us()==80);
    s.retire(4); s.leave(4);
    // Native device completion is an explicit barrier. It cannot advance virtual deadlines.
    s.ready(5,100); s.enter(5);
    saved=s.begin_external(5);
    s.ready(6,1);
    std::promise<void> arrived;
    auto event = std::async(std::launch::async,[&] {
        arrived.set_value(); s.enter(6); s.retire(6); s.leave(6);
    });
    arrived.get_future().get();
    assert(s.now_us()==80);
    s.end_external(5,saved);
    s.retire(5); s.leave(5); event.get();
    // Waking a dormant thread must not enroll work that has no host executor.
    s.retire(6); s.wake(6);
    s.ready(7,100); s.enter(7); s.retire(7); s.leave(7);
    Scheduler off(false); off.enter(99); off.leave(99); assert(off.now_us()==0);
}
