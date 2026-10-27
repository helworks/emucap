// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "emucap_rpcs3_linkage.h"
#include "native_resources.h"
#include "main_module_projection.h"
#include <optional>
namespace emucap_rpcs3::native_prx {
// Called once after the native compiled catalog initialization, before guest
// HLE code. Observer comparisons later reject changed pointer associations.
void remember_catalog(linkage::References, std::string error);
bool catalog(linkage::References&, std::string&);
// Defined by the PPUModule.cpp temporary native hook (type is TU-private).
bool capture_linkage(prx::References&, linkage::State&, std::string&);
bool capture_names(const std::function<bool()>& frozen, std::vector<std::pair<std::string, uint64_t>>&, std::string&);
struct Captured {
  std::vector<prx::State> modules;
  linkage::State linkage;
  std::optional<main_module::State> main;
  uint64_t extra_segment_bytes = 0;
};
bool capture(const std::function<bool()>& frozen, Captured&, std::string&);
}
