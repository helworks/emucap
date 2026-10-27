#include "emucap_xenia_digest.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
using namespace emucap_xenia_replay;

int main() {
  int failures = 0;
  std::string error;
  char temporary[] = "/tmp/emucap-xenia-profile-XXXXXX";
  if (!mkdtemp(temporary)) return 2;
  const std::string base = temporary;
  const std::string stale = base + "/restart-1";
  if (mkdir(stale.c_str(), 0755)) return 2;
  std::ofstream(stale + "/sentinel") << "stale";
  std::string fresh;
  if (!restart_profile(base, 1, fresh, error) || fresh == stale) {
    std::fputs("FAIL: restart must not reuse an existing profile\n", stderr);
    failures++;
  }
  if (fresh != stale && !fresh.empty()) rmdir(fresh.c_str());
  unlink((stale + "/sentinel").c_str());
  rmdir(stale.c_str());
  rmdir(base.c_str());
  const int mappings[] = {MAP_PRIVATE | MAP_ANONYMOUS, MAP_SHARED | MAP_ANONYMOUS};
  for (int flags : mappings) {
    const size_t size = (size_t)sysconf(_SC_PAGESIZE);
    auto* bytes = static_cast<uint8_t*>(mmap(nullptr, size, PROT_READ | PROT_WRITE,
                                            flags, -1, 0));
    if (bytes == MAP_FAILED) return 2;
    bytes[0] = 0xa5;
    Digest readable;
    if (!readable.memory(bytes, size, error)) return 2;
    if (mprotect(bytes, size, PROT_NONE)) return 2;
    pid_t child = fork();
    if (child == 0) {
      Digest protected_digest;
      if (!protected_digest.memory(bytes, size, error) || protected_digest.value != readable.value) _exit(3);
      _exit(0);
    }
    int status = 0;
    if (child < 0 || waitpid(child, &status, 0) != child) return 2;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      std::fputs("FAIL: protected guest bytes must be hashed without an access fault\n", stderr);
      return 1;
    }
    // Validation must not make the guest page readable.
    child = fork();
    if (child == 0) { volatile uint8_t value = bytes[0]; (void)value; _exit(0); }
    if (child < 0 || waitpid(child, &status, 0) != child || !WIFSIGNALED(status)) {
      std::fputs("FAIL: hashing must preserve page protection\n", stderr);
      return 1;
    }
    if (mprotect(bytes, size, PROT_READ | PROT_WRITE)) return 2;
    bytes[0] ^= 0xff;
    if (mprotect(bytes, size, PROT_NONE)) return 2;
    Digest changed;
    if (!changed.memory(bytes, size, error) || changed.value == readable.value) {
      std::fputs("FAIL: changes inside protected pages must change the digest\n", stderr);
      return 1;
    }
    Digest invalid;
    if (invalid.memory(nullptr, size, error) || error.empty()) {
      std::fputs("FAIL: unmapped memory must return an explicit error\n", stderr);
      return 1;
    }
    munmap(bytes, size);
  }
  if (failures) return 1;
  std::puts("emucap_xenia_digest_test: ok");
}
