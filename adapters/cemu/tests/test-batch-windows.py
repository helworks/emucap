"""Compile the actual Cemu batch-window reader (fixed_window) against a stub MMU and check it:
reads inside a mapped window return the guest bytes, every out-of-window or unmapped span fails
without writing the output buffer, and the windows are MEM1/MEM2 exactly."""
from pathlib import Path
import os, re, subprocess, tempfile

A = Path(__file__).resolve().parents[1]
text = (A / 'host/emucap_cemu.cpp').read_text()


def body(signature, source=text):
    start = source.index(signature)
    at = source.index('{', start)
    depth, end = 1, at + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


consts = re.search(r'constexpr uint32_t kMem1Base[^\n]*\nconstexpr uint32_t kMem2Base[^\n]*\n', text).group(0)
window = body('Region fixed_window(')
registration = body('if (emucap_det_enabled()) {\n\t\t\tregions_.push_back(fixed_window')

prefix = r'''
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
using uint32 = uint32_t; using MPTR = uint32_t;
struct Region {
	std::string name; uint64_t size = 0; bool writable = true; bool batch = true;
	std::function<bool(uint64_t, uint8_t*, size_t)> read;
	std::function<bool(uint64_t, const uint8_t*, size_t)> write;
};
// Stub MMU: MEM1 and MEM2 mapped unless a test unmaps them; bytes are a function of the address.
bool mem1_mapped = true, mem2_mapped = true;
static uint8_t page[4096];
bool memory_isAddressRangeAccessible(MPTR va, uint32 n) {
	auto in = [&](uint64_t b, uint64_t s, bool m) { return m && va >= b && (uint64_t)va + n <= b + s; };
	return in(0xF4000000u, 0x02000000u, mem1_mapped) || in(0x10000000u, 0x40000000u, mem2_mapped);
}
uint8_t* memory_getPointerFromVirtualOffset(uint32 va) {
	for (int i = 0; i < 4096; i++) page[i] = (uint8_t)((va + i) * 131u >> 3);
	return page;
}
bool emucap_det_enabled() { return true; }
'''
main = r'''
int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
int main() {
	std::vector<Region> regions_;
	''' + registration + r'''
	CHECK(regions_.size() == 2);
	CHECK(regions_[0].name == "mem1" && regions_[0].size == 0x02000000u && regions_[0].batch && !regions_[0].writable && !regions_[0].write);
	CHECK(regions_[1].name == "mem2" && regions_[1].size == 0x40000000u && regions_[1].batch && !regions_[1].writable && !regions_[1].write);
	uint8_t out[64]; uint8_t want[64];
	// mapped read returns the guest bytes at base + offset
	CHECK(regions_[1].read(0x1000, out, 64));
	std::memcpy(want, memory_getPointerFromVirtualOffset(0x10001000u), 64);
	CHECK(std::memcmp(out, want, 64) == 0);
	CHECK(regions_[0].read(0x01FFFFC0, out, 64));
	std::memcpy(want, memory_getPointerFromVirtualOffset(0xF5FFFFC0u), 64);
	CHECK(std::memcmp(out, want, 64) == 0);
	// out of window / zero length: fail, buffer untouched
	std::memset(out, 0xEE, 64);
	CHECK(!regions_[0].read(0x02000000, out, 1));
	CHECK(!regions_[0].read(0x01FFFFC1, out, 64));
	CHECK(!regions_[1].read(0x3FFFFFFF, out, 2));
	CHECK(!regions_[1].read(0xFFFFFFFFull, out, 2));
	CHECK(!regions_[1].read(0, out, 0));
	// unmapped: fail, no zero fill
	mem2_mapped = false;
	CHECK(!regions_[1].read(0, out, 64));
	mem1_mapped = false;
	CHECK(!regions_[0].read(0, out, 64));
	bool untouched = true; for (int i = 0; i < 64; i++) untouched &= out[i] == 0xEE;
	CHECK(untouched);
	std::printf(fails ? "batch windows: %d failures\n" : "batch windows: ok\n", fails);
	return fails != 0;
}
'''
with tempfile.TemporaryDirectory() as d:
    src = Path(d) / 't.cpp'
    src.write_text(prefix + consts + window + '\n' + main)
    exe = Path(d) / 't'
    subprocess.run(['g++', '-std=c++17', '-O1', '-Wall', '-o', str(exe), str(src)], check=True)
    raise SystemExit(subprocess.run([str(exe)]).returncode)
