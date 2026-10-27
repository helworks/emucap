// Exercise real replay payload validation without linking the emulator.
#include "emucap_xenia_replay.h"
#include <cstdio>
using namespace emucap_xenia_replay;

int main() {
  int failures = 0;
  auto check = [&](bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); failures++; }
  };
  auto accepts = [](const std::vector<uint8_t>& bytes) {
    uint64_t frame = 0, digest = 0;
    std::vector<ReplayEvent> log;
    std::string error;
    return decode_log(bytes, frame, digest, log, error);
  };
  check(accepts(encode_log(2, 123, {{0, 0, 0x8000, {}}, {2, 1, 0x10000000, {1, 2}}})),
        "ordered button and memory changes are accepted");
  check(!accepts(encode_log(2, 123, {{2, 1, 0x10000000, {1}}, {0, 0, 0x8000, {}}})),
        "retroactive event must not be silently skipped");
  check(!accepts(encode_log(2, 123, {{0, 3, 0x10000000, {1}}})),
        "unknown event type must not be treated as a write");
  check(!accepts(encode_log(2, 123, {{0, 0, 0x8000, {1}}})),
        "buttons cannot carry a memory payload");
  check(!accepts(encode_log(2, 123, {{0, 1, 0x10000000, {}}})),
        "empty memory writes are rejected");
  check(!accepts(encode_log(2, 123, {{0, 1, 0x1fffffff, {1, 2}}})),
        "physical writes cannot overflow physical RAM");
  check(!accepts(encode_log(2, 123, {{3, 0, 0x8000, {}}})),
        "events after the saved frame are rejected");
  auto trailing = encode_log(2, 123, {});
  trailing.push_back(0);
  check(!accepts(trailing), "unconsumed payload bytes are rejected");
  auto truncated = encode_log(2, 123, {{0, 1, 0x10000000, {1, 2}}});
  truncated.pop_back();
  check(!accepts(truncated), "truncated writes are rejected");
  check(!accepts(encode_log(2, 123, {{0, 2, 0xffffffff, {1, 2}}})),
        "virtual writes cannot wrap the address space");
  uint64_t frame = 0, digest = 0;
  std::vector<ReplayEvent> decoded;
  std::string error;
  const auto mixed = encode_log(2, 123, {{0, 0, 0x1000, {}}, {1, 1, 0x100000, {0xff}},
                                        {2, 2, 0x82000000, {0xaa, 0xbb}}});
  const bool valid = decode_log(mixed, frame, digest, decoded, error);
  check(valid && frame == 2 && digest == 123 && decoded.size() == 3,
        "checkpoint header and mixed event count survive serialization");
  if (valid && decoded.size() == 3) {
    check(decoded[1].kind == 1 && decoded[1].value == 0x100000 && decoded[1].data == std::vector<uint8_t>{0xff},
          "physical mutation survives serialization");
    check(decoded[2].kind == 2 && decoded[2].value == 0x82000000 && decoded[2].data == std::vector<uint8_t>({0xaa, 0xbb}),
          "virtual mutation survives serialization");
  }
  if (failures) return 1;
  std::puts("emucap_xenia_replay_test: ok");
}
