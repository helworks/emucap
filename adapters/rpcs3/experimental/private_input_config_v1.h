// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "Emu/system_config.h"
#include "Emu/Io/pad_config.h"

namespace emucap_rpcs3::private_input_config_v1
{
struct Prepared
{
    std::string io_before,io_after,input_before,input_after,requested_io,requested_input;
    bool operator==(const Prepared&) const = default;
};
// Preparation only: clone actual Native config, validate on the clones, return
// complete resolved strings. No actual g_cfg/g_cfg_input value application;
// constructs Native nodes and advances cfg::_base::id_counter, requiring real
// constructor/config-writer exclusion. No FXO/filesystem/Pad/seal application.
// The future owner must prove pre-birth/pre-seal phase and unchanged originals,
// apply io_after/input_after BEFORE Backup config/static seal, then compare the
// actual full g_cfg/g_cfg_input bytes. This API supplies none of those proofs.
// Compile its out-of-line implementation with exceptions for YAML diagnostics.
bool prepare(const cfg_root::node_io&,const cfg_input&,std::string_view requested_io,
             std::string_view requested_input,Prepared&,std::string& error);
// Runtime alternative: no cfg node construction/ID allocation. The Native
// caller must hold the real pre-birth config-writer phase BEFORE calling this.
// Invalid byte policies leave targets unchanged. An unexpected parser/allocation
// failure after application requires aborting boot before any candidate birth.
bool load_existing(cfg_root::node_io&,cfg_input&,std::string_view requested_io,
                   std::string_view requested_input,Prepared&,std::string& error);
}
