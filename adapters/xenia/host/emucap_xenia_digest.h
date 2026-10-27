// Xenia replay validation helpers. SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

namespace emucap_xenia_replay {
inline bool restart_profile(const std::string& base, unsigned restart, std::string& home, std::string& error) {
  std::string pattern = base + "/restart-" + std::to_string(restart) + "-XXXXXX";
  if (!mkdtemp(pattern.data())) {
    error = std::string("cannot create restart profile: ") + std::strerror(errno);
    return false;
  }
  home = std::move(pattern);
  return true;
}

class Digest {
public:
  Digest() : fd_(open("/proc/self/mem", O_RDONLY | O_CLOEXEC)) {}
  ~Digest() { if (fd_ >= 0) close(fd_); }
  Digest(const Digest&) = delete;
  Digest& operator=(const Digest&) = delete;
  uint64_t value = 14695981039346656037ull;
  void word(uint64_t v) { value = (value ^ v) * 1099511628211ull; }
  // Linux's self-memory reader bypasses page protection without changing the guest's mapping
  // or triggering its MMIO/data-provider handlers. Unmapped bytes return an error, not SIGSEGV.
  bool memory(const void* data, size_t size, std::string& error, std::FILE* dump = nullptr) {
    const uintptr_t address = reinterpret_cast<uintptr_t>(data);
    if (fd_ < 0 || address > INT64_MAX || size > INT64_MAX - address) {
      error = "cannot open or address guest memory for replay validation";
      return false;
    }
    uint8_t buffer[65536];
    size_t done = 0;
    while (done < size) {
      const size_t chunk = size - done < sizeof(buffer) ? size - done : sizeof(buffer);
      size_t read = 0;
      while (read < chunk) {
        const ssize_t n = pread(fd_, buffer + read, chunk - read, (off_t)(address + done + read));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
          error = "cannot read guest memory for replay validation";
          return false;
        }
        read += (size_t)n;
      }
      if (dump && std::fwrite(buffer, 1, chunk, dump) != chunk) {
        error = "cannot write replay validation trace";
        return false;
      }
      bytes(buffer, chunk);
      done += chunk;
    }
    return true;
  }
private:
  int fd_;
  void bytes(const uint8_t* p, size_t size) {
    while (size >= 8) {
      uint64_t v;
      std::memcpy(&v, p, 8);
      word(v); p += 8; size -= 8;
    }
    while (size--) word(*p++);
  }
};
}  // namespace emucap_xenia_replay
