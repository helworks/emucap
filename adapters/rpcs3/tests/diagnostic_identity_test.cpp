// SPDX-License-Identifier: GPL-2.0-or-later
#ifdef EMUCAP_DIAGNOSTIC_NATIVE_TEST
#include "stdafx.h"
#include "Emu/IdManager.h"
#endif
#include "emucap_rpcs3_diagnostic_identity.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
namespace d=emucap_rpcs3::diagnostic_identity;
#ifdef EMUCAP_DIAGNOSTIC_NATIVE_TEST
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid(){return 1;} }
namespace fmt { [[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();} }
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
volatile bool emucap_test_forbid_native=true;
std::array<d::Binding,2> emucap_test_netctl_bindings();
std::array<d::Binding,2> emucap_test_nv4097_bindings();
namespace {
unsigned checks=0;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
}
int main(){
  check(!g_fxo->is_init(),"no native FXO initialization before main");
  const auto net=emucap_test_netctl_bindings(),nv=emucap_test_nv4097_bindings();
  check(net[0].descriptor!=nv[0].descriptor&&net[0].destroy!=nv[0].destroy,"distinct actual local types and native destructors");
  check(net[0].native_name==nv[0].native_name,"actual native raw-name collision reproduced");
  check(net[0].native_name=="logged_t","actual full native descriptor name verified");
  check(net[0].size==256&&net[0].alignment==1&&nv[0].size==256&&nv[0].alignment==1,"both actual native layouts compile to 256 bytes alignment 1");
  int objects[3];std::array<d::Entry,2> entries{{{net[0].native_name,net[0].descriptor,net[0].destroy,objects},
                                              {nv[0].native_name,nv[0].descriptor,nv[0].destroy,objects+1}}};
  std::string error;std::vector<d::Receipt> baseline,out;
  check(d::identify(entries,baseline,error)&&baseline.size()==2&&baseline[0].family=="cellNetCtl.logged_t"&&baseline[1].family=="nv4097.logged_t","actual deferred EOF providers identify both colliding native descriptors");
  entries[0]={net[1].native_name,net[1].descriptor,net[1].destroy,objects+2};
  entries[1]={nv[1].native_name,nv[1].descriptor,nv[1].destroy,objects};
  check(d::identify(entries,out,error)&&out==baseline,"actual explicit-init descriptor variants and object relocation invariant");
  auto wrong=entries;wrong[0].destroy=nv[0].destroy;out=baseline;
  check(!d::identify(wrong,out,error)&&out==baseline,"actual cross-type destruction callback substitution fails atomically");
  wrong=entries;wrong[0].descriptor=nv[0].descriptor;
  check(!d::identify(wrong,out,error)&&out==baseline,"same raw name cannot conceal wrong native descriptor");
  check(d::identify({},out,error)&&!out[0].present&&!out[1].present,"native identity inventory can record absence without FXO get");
  check(!g_fxo->is_init(),"neither native function nor FXO constructor was needed");
  std::cout<<"native logged_t receipts: cellNetCtl.logged_t size="<<net[0].size<<" align="<<net[0].alignment
           <<"; nv4097.logged_t size="<<nv[0].size<<" align="<<nv[0].alignment<<"; raw name="<<net[0].native_name<<'\n';
  std::cout<<"rpcs3_diagnostic_identity native: "<<checks<<" checks PASS\n";
}
#else
namespace {
unsigned checks=0,provider_calls=0;
void check(bool ok,const char* why) {++checks;if(!ok){std::cerr<<"FAIL "<<why<<'\n';std::exit(1);}}
void destroy_a(void*) noexcept {} void destroy_b(void*) noexcept {}
int descriptor[8],object[4];
std::array<d::Binding,4> bindings() {
  return {{{"cellNetCtl.logged_t","logged_t",descriptor,destroy_a,256,1},
           {"cellNetCtl.logged_t","logged_t",descriptor+1,destroy_a,256,1},
           {"nv4097.logged_t","logged_t",descriptor+2,destroy_b,256,1},
           {"nv4097.logged_t","logged_t",descriptor+3,destroy_b,256,1}}};
}
std::array<d::Binding,2> net_provider(){++provider_calls;auto b=bindings();return {b[0],b[1]};}
std::array<d::Binding,2> nv_provider(){++provider_calls;auto b=bindings();return {b[2],b[3]};}
}
int main(){
  auto b=bindings();
  std::array<d::Entry,2> e{{{"logged_t",descriptor,destroy_a,object},
                           {"logged_t",descriptor+2,destroy_b,object+1}}};
  std::vector<d::Receipt> baseline,out;std::string error;
  check(d::identify_entries(e,b,baseline,error),"colliding raw names retain two distinct logical families");
  check(baseline.size()==2&&baseline[0].family=="cellNetCtl.logged_t"&&baseline[1].family=="nv4097.logged_t"&&baseline[0].present&&baseline[1].present,"canonical tagged receipts");
  check(baseline[0].size==256&&baseline[1].alignment==1,"native layout receipt retained");
  e[0].object=object+2;e[1].object=object+3;
  check(d::identify_entries(e,b,out,error)&&out==baseline,"object relocation cannot change identity receipt");
  std::reverse(e.begin(),e.end());std::reverse(b.begin(),b.end());
  check(d::identify_entries(e,b,out,error)&&out==baseline,"entry and provider order independent");
  b=bindings();e={{{"logged_t",descriptor+1,destroy_a,object},{"logged_t",descriptor+3,destroy_b,object+1}}};
  check(d::identify_entries(e,b,out,error)&&out==baseline,"explicit-init native descriptor variants recognize same family");
  check(d::identify_entries({},b,out,error)&&out.size()==2&&!out[0].present&&!out[1].present,"absence does not construct an object");
  auto reject=[&](auto entries,auto table,const char* why){out=baseline;error.clear();check(!d::identify_entries(entries,table,out,error)&&out==baseline&&!error.empty(),why);};
  auto bad=e;bad[0].descriptor=descriptor+7;reject(bad,b,"unknown descriptor rejects atomically");
  bad=e;bad[0].destroy=destroy_b;reject(bad,b,"same descriptor with wrong destroy rejects");
  bad=e;bad[0].native_name="wrong scope::logged_t";reject(bad,b,"full native name participates in match");
  bad=e;bad[0].object=nullptr;reject(bad,b,"null initialized object rejects");
  bad=e;bad[1]=bad[0];reject(bad,b,"duplicate initialized family rejects");
  auto wrong=b;wrong[2].descriptor=wrong[0].descriptor;reject(e,wrong,"one native descriptor cannot bind two families");
  wrong=b;wrong[1]=wrong[0];reject(e,wrong,"duplicate binding is not deduplicated");
  wrong=b;wrong[0].family="unknown.logged_t";reject(e,wrong,"unknown logical family rejects");
  wrong=b;wrong[1].size=512;reject(e,wrong,"contradictory layout receipt rejects");
  wrong=b;wrong[0].destroy=nullptr;reject(e,wrong,"missing native destroy rejects");
  reject(e,std::span(b).first(3),"incomplete provider inventory rejects");
  wrong=b;for(auto& v:wrong)v.descriptor=descriptor+4+(&v-wrong.data());
  auto relocated=e;relocated[0].descriptor=descriptor+5;relocated[1].descriptor=descriptor+7;
  check(d::identify_entries(relocated,wrong,out,error)&&out==baseline,"native descriptor relocation never joins receipt");
  d::register_provider(net_provider);d::register_provider(nv_provider);
  check(provider_calls==0,"startup registration never reads native descriptors");
  check(d::identify(e,out,error)&&out==baseline&&provider_calls==2,"deferred provider observation");
  d::register_provider(net_provider);out=baseline;
  check(!d::identify(e,out,error)&&out==baseline,"double provider registration fails closed");
  std::cout<<"rpcs3_diagnostic_identity: "<<checks<<" checks PASS\n";
}
#endif
