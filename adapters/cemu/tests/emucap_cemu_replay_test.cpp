// Exercise real replay payload validation without linking the emulator.
#include "emucap_cemu_replay.h"
#include <cstdio>
using namespace emucap_cemu_replay;

int main() {
  int failures = 0;
  auto check = [&](bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); failures++; }
  };
  auto accepts = [](const std::vector<uint8_t>& bytes) {
    uint64_t frame = 0, digest = 0;
    std::vector<LoggedInput> log;
    std::string error;
    return decode_log(bytes, frame, digest, log, error);
  };
  check(accepts(encode_log(2, 123, {{0, 0, 0x8000, {}}, {2, 1, 0x10000000, {1, 2}}})),
        "ordered button and memory changes are accepted");
  check(!accepts(encode_log(2, 123, {{2, 1, 0x10000000, {1}}, {0, 0, 0x8000, {}}})),
        "retroactive event must not be silently skipped");
  check(!accepts(encode_log(2, 123, {{0, 2, 0x10000000, {1}}})),
        "unknown event type must not be treated as a write");
  check(!accepts(encode_log(2, 123, {{0, 0, 0x8000, {1}}})),
        "buttons cannot carry a memory payload");
  check(!accepts(encode_log(2, 123, {{0, 1, 0x10000000, {}}})),
        "empty memory writes are rejected");
  check(!accepts(encode_log(2, 123, {{0, 1, 0xffffffff, {1, 2}}})),
        "memory writes cannot overflow the guest address space");
  check(!accepts(encode_log(2, 123, {{3, 0, 0x8000, {}}})),
        "events after the saved frame are rejected");
  auto trailing = encode_log(2, 123, {});
  trailing.push_back(0);
  check(!accepts(trailing), "unconsumed payload bytes are rejected");
  auto truncated = encode_log(2, 123, {{0, 1, 0x10000000, {1, 2}}});
  truncated.pop_back();
  check(!accepts(truncated), "truncated writes are rejected");
  uint64_t frame = 0, memory = 0, cpu = 0;
  std::vector<LoggedInput> log;
  std::string error;
  check(decode_log(encode_log(2, 123, {}, 0x123456789abcdef0ULL), frame, memory, log, error, &cpu)
        && frame == 2 && memory == 123 && cpu == 0x123456789abcdef0ULL,
        "CPU/context digest round trips independently of RAM digest");
  auto legacy = encode_log(2, 123, {});
  legacy[7] = '1';
  check(!accepts(legacy), "legacy states cannot bypass mandatory PPC validation");
  if (failures) return 1;
  std::puts("emucap_cemu_replay_test: ok");
}
