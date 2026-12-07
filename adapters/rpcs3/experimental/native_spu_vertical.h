// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <utility>
class cpu_thread;class ppu_thread;class spu_thread;struct lv2_spu_group;struct spu_mfc_cmd;
namespace emucap_rpcs3::native_spu_vertical {
using NativeBody=void(*)(void*);
bool enabled();
void run_cpu(cpu_thread&,NativeBody,void*);
void run_dma(spu_thread*,const spu_mfc_cmd&,uint8_t*,NativeBody,void*);
uint32_t construct_id(uint32_t,lv2_spu_group*,bool isolated);
void guard_opcode(spu_thread&,uint32_t);
void guard_read(spu_thread&,uint32_t);
bool before_read(spu_thread&,uint32_t);
void guard_write(spu_thread&,uint32_t,uint32_t);
bool before_write(spu_thread&,uint32_t,uint32_t);
void guard_stop(spu_thread&,uint32_t);
void guard_fast_call(spu_thread&);
[[noreturn]] void reject_escape(spu_thread&);
bool retry_wait(spu_thread&);
bool join_wait(ppu_thread&);
void reject_partial_wait(cpu_thread&);
void mailbox_write_begin(ppu_thread&,spu_thread&);
void record_exception(cpu_thread&,const std::string&) noexcept;
void thread_cleanup(cpu_thread&) noexcept;
void require_healthy();
bool capture_allowed(std::string&);
std::vector<std::pair<std::string,uint64_t>> semantic_words();
void mailbox_written(ppu_thread&,spu_thread&);
void retire(ppu_thread&,spu_thread&);

}
