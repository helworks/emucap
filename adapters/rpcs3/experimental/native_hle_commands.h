// Experimental GCM interrupt command ownership. No native object layout changes.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
class ppu_thread;
class cpu_thread;
struct cmd64;
namespace rsx { class thread; }
namespace emucap_rpcs3::native_scheduler {
// Release the FIFO gate between these two parts, before delegated delivery.
bool prepare_command_wait(ppu_thread&);
bool commit_command_wait(ppu_thread&);
}
namespace emucap_rpcs3::native_hle_commands {
bool enabled();
// Metadata registration ONLY inside the creator; never enters/waits on Core.
void created(::rsx::thread&, ppu_thread&);
// Actual source actor, after the creating HLE returned and released its locks.
bool synchronize(cpu_thread&, std::string&);
bool synchronize(ppu_thread&, std::string&);
bool tracked(const ppu_thread&);
class QueueGuard {
public:
  explicit QueueGuard(ppu_thread&);
  void producer(std::initializer_list<cmd64>);
private:
  ppu_thread* ppu_;
  std::unique_lock<std::mutex> lock_;
};
// Takes over only the registered real interrupt's native command-wait loop.
cmd64 wait(ppu_thread&);
void returned(ppu_thread&);
bool sleep(ppu_thread&);
bool post(::rsx::thread&, uint64_t native_us, const std::function<void(uint64_t)>&, std::string&);
bool idle();
// Called only under a real frozen controller lease + IDM lifetimes.
bool capture(uint64_t generation, const std::function<bool()>& frozen,
             std::vector<std::pair<std::string,uint64_t>>&, std::string&);
}
