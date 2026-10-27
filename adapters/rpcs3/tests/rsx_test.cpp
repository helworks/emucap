// Register and shader bits survive observation without native save side effects.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_rsx.h"
#include <array>
#include <cassert>
#include <cfenv>
struct Bank {
    uint32_t latch=0x12345678;
    std::array<uint32_t,8> registers{};
    std::array<uint32_t,8> transform_program{};
    std::array<std::array<uint32_t,4>,2> transform_constants{};
    const void* host_cache=nullptr;
};
int main() {
    Bank bank;
    for(uint32_t i=0;i<8;++i) {
        bank.registers[i]=0x80000000u+i;
        bank.transform_program[i]=0xf0000000u+i;
        bank.transform_constants[i/4][i%4]=0x7f800001u+i; // Signaling NaN payload bits.
    }
    const auto before=bank;
    std::vector<uint32_t> words;
    std::string error="stale";
    std::feclearexcept(FE_ALL_EXCEPT);
    assert(emucap_rpcs3::rsx::capture_method_bank(bank,words,error));
    assert(error.empty() && !std::fetestexcept(FE_INVALID));
    std::vector<uint32_t> expected{1,bank.latch,8};
    expected.insert(expected.end(),bank.registers.begin(),bank.registers.end());
    expected.push_back(8);
    expected.insert(expected.end(),bank.transform_program.begin(),bank.transform_program.end());
    expected.push_back(2); expected.push_back(4);
    for(const auto& row:bank.transform_constants) expected.insert(expected.end(),row.begin(),row.end());
    assert(words==expected && bank.registers==before.registers &&
        bank.transform_constants==before.transform_constants && bank.latch==before.latch);
    Bank moved=bank; moved.host_cache=&moved;
    std::vector<uint32_t> other;
    assert(emucap_rpcs3::rsx::capture_method_bank(moved,other,error) && other==words);
    moved.transform_constants[1][3]^=1;
    assert(emucap_rpcs3::rsx::capture_method_bank(moved,other,error) && other!=words);
    moved=bank; moved.registers[5]^=1;
    assert(emucap_rpcs3::rsx::capture_method_bank(moved,other,error) && other!=words);
    moved=bank; moved.transform_program[6]^=1;
    assert(emucap_rpcs3::rsx::capture_method_bank(moved,other,error) && other!=words);
    moved=bank; moved.latch^=1;
    assert(emucap_rpcs3::rsx::capture_method_bank(moved,other,error) && other!=words);
    struct Invalid {
        uint32_t latch=0;
        std::array<uint32_t,1> registers{},transform_program{};
        std::array<std::array<uint32_t,3>,1> transform_constants{};
    } invalid;
    other={99};
    assert(!emucap_rpcs3::rsx::capture_method_bank(invalid,other,error));
    assert((other==std::vector<uint32_t>{99}) && !error.empty());
}
