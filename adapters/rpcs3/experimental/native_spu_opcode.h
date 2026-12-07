// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "native_spu_execution.h"
#include <cstddef>
#include <cstdint>
class spu_thread;
namespace emucap_rpcs3::native_spu_opcode {
using NativeBody=void(*)(void*);
// Implemented in the EH adapter TU. No ownership/throw/try inline in Native TUs.
bool execute(spu_thread&,NativeBody,void*);
void mark(uint32_t,native_spu_execution::Completion);
size_t depth() noexcept;
size_t active_count() noexcept;
bool owns(uint32_t) noexcept;
void reject_nested_fast_call();
}
