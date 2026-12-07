#!/usr/bin/env python3
"""Probe actual scheduler admission with observable CV transport, never host deadlines."""
from pathlib import Path
import hashlib
import subprocess
import tempfile
import sys

header = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1] / "host/emucap_vita_scheduler.h"
text = header.read_text()
needle = "std::condition_variable cv_;"
if text.count(needle) != 1:
    raise RuntimeError("scheduler CV seam changed; review probe binding")
preamble = r"""
#include <condition_variable>
#include <future>
#include <atomic>
#include <mutex>
#include <thread>
#include <cstdio>
namespace observation {
thread_local bool watch = false;
std::promise<void> predicate_observed;
std::promise<void> owner_released;
std::shared_future<void> release = owner_released.get_future().share();
std::atomic<bool> first_allowed = false;
class ConditionVariable {
    std::condition_variable cv;
public:
    template<class Lock, class Predicate>
    void wait(Lock& lock, Predicate predicate) {
        cv.wait(lock,[&] {
            bool allowed = predicate();
            if (watch) {
                watch = false;
                first_allowed.store(allowed);
                // Only the test transport pauses here. Release the scheduler mutex,
                // let its real owner leave, then recheck its original predicate.
                lock.unlock();
                predicate_observed.set_value();
                release.wait();
                lock.lock();
                return predicate();
            }
            return allowed;
        });
    }
    void notify_all() { cv.notify_all(); }
};
}
"""
body = r"""
int main() {
    emucap_vita::Scheduler scheduler(true);
    scheduler.ready(41,100);
    scheduler.enter(41);
    scheduler.enter(41);
    if(scheduler.current()!=41) return 2;
    auto observed = observation::predicate_observed.get_future();
    auto contender = std::async(std::launch::async,[&] {
        observation::watch = true;
        scheduler.enter(41);
        bool owned = scheduler.current()==41;
        scheduler.leave(41);
        return owned;
    });
    observed.get();
    bool foreign_allowed = observation::first_allowed.load();
    bool original_retained = scheduler.current()==41;
    scheduler.leave(41);
    bool recursive_retained = scheduler.current()==41;
    scheduler.leave(41);
    observation::owner_released.set_value();
    bool eventual_owner = contender.get();
    // Join the worker before reporting any failure; no test assertion strands it.
    if(foreign_allowed || !original_retained || !recursive_retained || !eventual_owner) {
        std::fprintf(stderr,
            "FAIL foreign_same_uid_admitted=%d original_owner=%d nested_owner=%d eventual_owner=%d\n",
            foreign_allowed,original_retained,recursive_retained,eventual_owner);
        return 1;
    }
    std::puts("PASS foreign UID alias waits; same-host recursion and real handoff preserved");
}
"""
with tempfile.TemporaryDirectory(prefix="vita-owner-") as directory:
    root = Path(directory)
    # No scheduler predicate/body is rewritten: only its CV transport is observed.
    generated = root / "probe.cpp"
    bound = root / "bound-scheduler.h"
    bound.write_text(text.replace(needle,"observation::ConditionVariable cv_;"))
    generated.write_text(preamble + '\n#include "bound-scheduler.h"\n' + body)
    binary = root / "probe"
    subprocess.run(["c++","-std=c++20","-pthread","-Wall","-Wextra","-Werror",
                    str(generated),"-o",str(binary)],check=True)
    print("scheduler source SHA256",hashlib.sha256(header.read_bytes()).hexdigest(),flush=True)
    subprocess.run([str(binary)],check=True)
