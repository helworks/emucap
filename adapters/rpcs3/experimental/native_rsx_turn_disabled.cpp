// Link-compatible private-feature rejection for builds without --rsx-turns.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "native_rsx_turn.h"
namespace emucap_rpcs3::native_rsx_turn {
bool enabled(){return false;}
bool bootstrap_gate(::rsx::thread&){return true;}
void owner_frame(::rsx::thread&,std::function<void()> body){body();}
bool run_owner(::rsx::thread&,std::function<bool()>){return false;}
void command(::rsx::thread&,uint32_t){}
void cache_fill_begin(const ::rsx::FIFO::FIFO_control&){}
void cache_fill_complete(const ::rsx::FIFO::FIFO_control&){}
void require_label(::rsx::thread&,uint32_t,uint32_t){}
bool prepare(ppu_thread&,std::optional<uint64_t>& epoch,std::string&){epoch.reset();return true;}
bool deliver(ppu_thread&,uint64_t,uint64_t,const std::function<bool()>&,const std::function<bool()>&,std::string& error){error="RSX turn support was not built";return false;}
bool capture(uint64_t,const std::function<bool()>&,std::vector<std::pair<std::string,uint64_t>>&,std::string&){return true;}
std::vector<std::pair<std::string,uint64_t>> semantic_words(){return {};}
void cancel(){}
}
