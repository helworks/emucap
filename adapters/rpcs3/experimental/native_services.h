// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
struct libio_sys_config;
struct avconf_manager;
namespace emucap_rpcs3::native_services {
using Words=std::vector<std::pair<std::string,uint64_t>>;
struct Projection {std::string family;Words words;};
struct Result {Words words;std::vector<Projection> families;};
using GetLibio=bool(*)(const ::libio_sys_config*&,std::string&);
using GetAvconf=bool(*)(const ::avconf_manager*&,std::string&);
void register_libio(GetLibio);
void register_avconf(GetAvconf);
bool get_avconf(const ::avconf_manager*&,std::string&);
// Exact registered Native path -> logical resource identity. Never guess from
// basename, strip a host prefix, hash a host path or open a backing in capture.
class Backing {
  std::string actual_,logical_;
public:
  bool establish(std::string actual,std::string logical,std::string& error) {
    if(actual.empty()||logical.empty()){error="empty native backing registration";return false;}
    if(!actual_.empty()&&(actual_!=actual||logical_!=logical)){error="native backing registration changed";return false;}
    actual_=std::move(actual);logical_=std::move(logical);error.clear();return true;
  }
  std::optional<std::string> resolve(std::string_view actual) const {
    if(actual_.empty()||actual!=actual_)return std::nullopt;
    return logical_;
  }
};
// Actual controlled Ready, before the first Guest instruction; no disk service.
bool prepare_backings(std::string&);
// Caller retains its actual IDM read lock, full controller/RSX generation and
// native CPU/HLE/loader/service/FXO lifetimes through the final validation.
bool capture(const std::function<bool()>& frozen,uint64_t generation,Result&,std::string&);
}
