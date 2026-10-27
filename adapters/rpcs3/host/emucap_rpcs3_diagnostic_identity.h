// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace emucap_rpcs3::diagnostic_identity {
// Instantiated immediately AFTER the unchanged local struct. ADL at EOF
// recovers that exact type without entering its native function or creating it.
namespace netctl {
struct Tag { friend auto expose_type(Tag); };
template<class Native> struct Expose {
  friend auto expose_type(Tag) { return std::type_identity<Native>{}; }
};
}
namespace nv4097 {
struct Tag { friend auto expose_type(Tag); };
template<class Native> struct Expose {
  friend auto expose_type(Tag) { return std::type_identity<Native>{}; }
};
}
using Destroy=void(*)(void*) noexcept;
struct Binding {
  std::string_view family,native_name;
  const void* descriptor=nullptr;
  Destroy destroy=nullptr;
  std::size_t size=0,alignment=0;
};
struct Entry {
  std::string_view native_name;
  const void* descriptor=nullptr;
  Destroy destroy=nullptr;
  const void* object=nullptr;
};
struct Receipt {
  std::string family,native_name;
  std::size_t size=0,alignment=0;
  bool present=false;
  bool operator==(const Receipt&) const=default;
};
using Provider=std::array<Binding,2>(*)();
// Startup stores ONLY function pointers. Descriptor reads run after native
// startup, under the caller's FXO lifetime/writer exclusion. Duplicate or null
// registration invalidates the registry rather than hiding ambiguity.
void register_provider(Provider);
// Entries must be the two diagnostic families selected by the native owner;
// unknown identities fail. No object is read, constructed, saved or destroyed.
// Exact pointer equality is used only for recognition, never serialization.
// Output has both fixed families in canonical order, including absence.
bool identify_entries(std::span<const Entry>,std::span<const Binding>,std::vector<Receipt>&,std::string&);
bool identify(std::span<const Entry>,std::vector<Receipt>&,std::string&);
struct Identification {
  std::vector<Receipt> receipts;
  std::vector<std::string> entry_families; // Same order/cardinality as input.
};
using Verify=std::function<bool(std::string&)>;
// Caller supplies its actual retained cut, not a cached bool. Every provider
// invocation and FINAL publication are bracketed; no provider runs after loss.
bool identify_guarded(std::span<const Entry>,const Verify&,Identification&,std::string&);
}
