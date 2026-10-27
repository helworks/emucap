// SPDX-License-Identifier: GPL-2.0-or-later
// Included after source-extracted native declarations. No mocked admission policy.
#include "admission_observer.h"
#include "emucap_rpcs3.h"
#include "emucap_rpcs3_fxo_admission.h"
#include "emucap_rpcs3_diagnostic_identity.h"
#include <cstdlib>
#include <algorithm>
#include <iostream>
#include <stdexcept>
namespace a=emucap_rpcs3::admission_observer;
namespace d=emucap_rpcs3::diagnostic_identity;
namespace {
unsigned checks=0;
unsigned provider_calls=0;
std::function<void(unsigned)> provider_action;
enum class Fault {none,duplicate_descriptor,wrong_destroy,wrong_family,wrong_name,wrong_size};
Fault fault=Fault::none;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
using Net=typename decltype(net_type())::type;
using Nv=typename decltype(nv_type())::type;
using HostLog=typename decltype(host_log_type())::type;
// Deducing the native iterator's public result exposes the real descriptor
// type without a patched header, synthetic descriptor or private-member hack.
using Info=std::remove_cvref_t<decltype((*g_fxo->begin()).first)>;
template<class T> std::array<d::Binding,2> bindings(std::string_view family){
    const Info* normal=&stx::type_counter<Info>::template type<T>;
    const auto* dynamic=&stx::typedata<Info,T,T>();
    return {d::Binding{family,normal->name,normal,normal->destroy,sizeof(T),alignof(T)},
            d::Binding{family,dynamic->name,dynamic,dynamic->destroy,sizeof(T),alignof(T)}};
}
std::array<d::Binding,2> net_provider(){
    ++provider_calls;if(provider_action)provider_action(provider_calls);
    auto pair=bindings<Net>("cellNetCtl.logged_t");
    if(fault==Fault::duplicate_descriptor)pair[1]=pair[0];
    if(fault==Fault::wrong_destroy)pair[1].destroy=bindings<Nv>("nv4097.logged_t")[1].destroy;
    if(fault==Fault::wrong_family)for(auto& b:pair)b.family="nv4097.logged_t";
    if(fault==Fault::wrong_name)for(auto& b:pair)b.native_name="other::logged_t";
    if(fault==Fault::wrong_size)pair[1].size=512;
    return pair;
}
std::array<d::Binding,2> nv_provider(){
    ++provider_calls;if(provider_action)provider_action(provider_calls);
    return bindings<Nv>("nv4097.logged_t");
}
struct UnknownFamily {atomic_t<bool> value=false;};
auto unknown_diagnostic_type(){
    struct logged_t {std::array<atomic_t<bool>,256> unrelated{};};
    return std::type_identity<logged_t>{};
}
auto duplicate_host_type(){struct log_t {atomic_t<bool> other=false;};return std::type_identity<log_t>{};}
using UnknownDiagnostic=typename decltype(unknown_diagnostic_type())::type;
using DuplicateHost=typename decltype(duplicate_host_type())::type;
auto inventory(){
    std::vector<std::pair<std::string,const void*>> entries;
    // Test caller uses this only with at least one ACTUALLY created entry.
    for(const auto& [type,object]:*g_fxo)entries.emplace_back(type.name,object);
    return entries;
}
a::Result stale(){
    a::Result r;r.admitted=true;r.raw_count=999;r.canonical_families={"old"};
    r.proofs={{"old",999,999,true}};r.diagnostics={{"old","old",999,999,true}};r.failure="old";return r;
}
bool clean_failure(const a::Result& output,const std::string& error){
    return !output.admitted&&!error.empty()&&output.failure==error&&output.failure!="old"&&
      !output.raw_count&&output.canonical_families.empty()&&output.proofs.empty()&&output.diagnostics.empty();
}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return 1;}}
namespace fmt {[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}

int main(){
    using Pause=emucap_rpcs3::PauseCoordinator;
    check(emucap_rpcs3::fxo_admission::catalog().size()==197,"real frozen 197-family policy included");
    Pause pause;coordinator=&pause;const auto generation=pause.request_pause();unsigned lease_calls=0;
    a::Guard guard;guard.coordinator=&pause;guard.generation=generation;
    guard.all_writers_excluded=guard.idm_lifetimes=guard.fxo_lifetimes=guard.fxo_created_entries=true;
    guard.verify_retained=[&](uint64_t gen,std::string&){++lease_calls;return gen==generation;};
    guard.diagnostic_providers={net_provider,nv_provider};
    std::string error;auto output=stale();
    check(!g_fxo->is_init(),"actual FXO starts uninitialized");
    check(!a::capture(guard,{},output,error)&&clean_failure(output,error)&&!provider_calls,"uninitialized native FXO rejects and clears old admission");
    g_fxo->reset();check(g_fxo->is_init(),"reset-only actual FXO is_init true, but NO created entry");
    auto empty_guard=guard;empty_guard.fxo_created_entries=false;lease_calls=provider_calls=0;output=stale();
    check(!a::capture(empty_guard,{},output,error)&&clean_failure(output,error)&&!lease_calls&&!provider_calls,
          "zero-created witness unavailable: reject BEFORE unsafe native begin/dereference");
    auto* net=g_fxo->init<Net>();auto* nv=g_fxo->init<Nv>();auto* projected=g_fxo->init<disable_precomp_t>();auto* host=g_fxo->init<HostLog>();
    check(net&&nv&&projected&&host,"four actual Native FXO fixture entries constructed before capture");
    const auto before=inventory();check(before.size()==4,"actual created iterator excludes other statically registered fixture types");
    const auto netb=bindings<Net>("cellNetCtl.logged_t"),nvb=bindings<Nv>("nv4097.logged_t");
    check(netb[0].descriptor!=netb[1].descriptor&&nvb[0].descriptor!=nvb[1].descriptor,"actual normal/dynamic descriptor pairs are distinct");
    check(netb[0].native_name=="logged_t"&&nvb[0].native_name=="logged_t"&&netb[0].destroy!=nvb[0].destroy,"actual raw-name collision requires descriptor AND destructor");
    check(sizeof(Net)==256&&sizeof(Nv)==256&&alignof(Net)==1&&alignof(Nv)==1,"source-extracted native declarations retain both layouts");
    std::vector<a::Proof> proof{{"disable_precomp_t",generation,1,true}};
    auto observe=[&](std::span<const a::Proof> supplied){output=stale();error="stale error";return a::capture(guard,supplied,output,error);};
    lease_calls=provider_calls=0;
    check(observe(proof)&&output.admitted&&error.empty()&&output.failure.empty(),"valid projected receipt plus identified diagnostics admits controlled fixture");
    const auto baseline=output;const unsigned final_lease_call=lease_calls;
    check(final_lease_call>1&&provider_calls==2,"baseline records all provider/verifier positions including final callback");
    check(output.raw_count==4&&output.canonical_families.size()==4&&output.proofs.size()==3&&output.diagnostics.size()==2,"full actual count preserved; only two diagnostic metadata proofs added");
    check(std::count(output.canonical_families.begin(),output.canonical_families.end(),"cellNetCtl.logged_t")==1&&
          std::count(output.canonical_families.begin(),output.canonical_families.end(),"nv4097.logged_t")==1&&
          std::count(output.canonical_families.begin(),output.canonical_families.end(),"logged_t")==0,"canonical raw collision retains TWO exact native families");
    check(output.diagnostics[0].present&&output.diagnostics[1].present&&output.diagnostics[0].size==256&&output.diagnostics[1].alignment==1,"typed diagnostic receipts contain identified presence/size/alignment only");
    check(inventory()==before&&!projected->disable.load()&&!host->logged.load(),"observation preserves created inventory and native state");
    net->logged_code.back()=true;nv->logged_cause[255]=0xff;
    check(observe(proof)&&output.canonical_families==baseline.canonical_families&&output.diagnostics==baseline.diagnostics,"logged flags are NOT claimed as projected guest bytes");
    check(!observe({})&&!output.admitted&&output.raw_count==4&&output.proofs.size()==2&&output.failure==error&&error.find("disable_precomp_t")!=std::string::npos,
          "missing projected proof returns false/full fresh census; never auto-fabricates a projected proof");
    for(unsigned field=0;field<3;++field){
        auto bad=proof;if(field==0)bad[0].generation=generation+1;if(field==1)bad[0].words=0;if(field==2)bad[0].complete=false;
        check(!observe(bad)&&!output.admitted&&output.raw_count==4&&!error.empty()&&output.failure==error,"stale/zero/incomplete projected receipt fails actual policy");
    }
    auto duplicate=proof;duplicate.push_back(proof[0]);
    check(!observe(duplicate)&&!output.admitted&&error.find("duplicate FXO coverage")!=std::string::npos,"duplicate projected receipt rejected without changing policy");
    duplicate=proof;duplicate.push_back({"cellNetCtl.logged_t",generation,3,true});
    check(!observe(duplicate)&&!output.admitted&&error.find("duplicate FXO coverage")!=std::string::npos,"caller diagnostic receipt duplicates actual identify metadata and fails");
    check(g_fxo->init<UnknownFamily>()!=nullptr,"construct actual unknown FXO entry");
    auto unknown_proof=proof;unknown_proof.push_back({std::string(g_fxo->get_name<UnknownFamily>()),generation,1,true});
    check(!observe(unknown_proof)&&!output.admitted&&output.raw_count==5&&output.canonical_families.size()==5&&error.find("unknown initialized FXO")!=std::string::npos,"complete full actual census keeps unknown entry even with a supplied proof");
    g_fxo->reset();check(g_fxo->init<HostLog>()!=nullptr,"actual host diagnostic fixture lifecycle");
    check(observe({})&&output.raw_count==1&&output.proofs.empty()&&!output.diagnostics[0].present&&!output.diagnostics[1].present,"absent diagnostics yield no fabricated present proof");
    check(g_fxo->init<DuplicateHost>()!=nullptr,"different actual type with same policy name initialized");
    check(!observe({})&&output.raw_count==2&&error.find("duplicate native census identity")!=std::string::npos,"full actual census does not deduplicate equal host diagnostic names");
    g_fxo->reset();check(g_fxo->init<UnknownDiagnostic>()!=nullptr,"actual unrelated raw logged_t initialized");
    check(!observe({})&&clean_failure(output,error),"same raw name/size/alignment cannot impersonate either native logged_t descriptor");
    g_fxo->reset();net=g_fxo->init<Net>();nv=g_fxo->init<Nv>();projected=g_fxo->init<disable_precomp_t>();
    check(net&&nv&&projected,"restore actual three-entry fixture for callback boundaries");
    for(const auto f:{Fault::duplicate_descriptor,Fault::wrong_destroy,Fault::wrong_family,Fault::wrong_name,Fault::wrong_size}){
        fault=f;check(!observe(proof)&&clean_failure(output,error),"diagnostic duplicate/contradictory identity binding fails atomically");
    }fault=Fault::none;
    std::vector<d::Entry> entries;
    for(const auto& [type,object]:*g_fxo)if(type.name=="logged_t")entries.push_back({type.name,&type,type.destroy,object});
    entries.push_back(entries.front());std::vector<d::Binding> pairs{netb.begin(),netb.end()};pairs.insert(pairs.end(),nvb.begin(),nvb.end());
    std::vector<d::Receipt> recognized;
    check(!d::identify_entries(entries,pairs,recognized,error)&&error.find("duplicate initialized diagnostic")!=std::string::npos,"real identity algorithm rejects repeated actual diagnostic entry (identity unit, not an invented native census)");
    for(unsigned field=0;field<9;++field){
        auto bad=guard;
        if(field==0)bad.generation=0;if(field==1)bad.coordinator=nullptr;
        if(field==2)bad.all_writers_excluded=false;if(field==3)bad.idm_lifetimes=false;
        if(field==4)bad.fxo_lifetimes=false;if(field==5)bad.fxo_created_entries=false;
        if(field==6)bad.verify_retained={};if(field==7)bad.diagnostic_providers[0]=nullptr;
        if(field==8)bad.diagnostic_providers[1]=bad.diagnostic_providers[0];
        lease_calls=provider_calls=0;output=stale();
        check(!a::capture(bad,proof,output,error)&&clean_failure(output,error)&&!provider_calls,"missing generation/identity/lease/nonempty witness/provider fails closed");
    }
    Pause other;const auto other_generation=other.request_pause();check(other_generation==generation,"identity test uses same numeric generation on different coordinator");
    auto wrong=guard;wrong.coordinator=&other;output=stale();
    check(!a::capture(wrong,proof,output,error)&&clean_failure(output,error),"same numeric generation never substitutes coordinator identity");
    for(unsigned mode=0;mode<7;++mode)for(unsigned point=1;point<=final_lease_call;++point){
        Pause local;coordinator=&local;auto local_guard=guard;local_guard.coordinator=&local;local_guard.generation=local.request_pause();unsigned calls=0;
        local_guard.verify_retained=[&](uint64_t gen,std::string& e){
            if(++calls==point){
                if(mode==0)local.resume(gen);if(mode==1)local.cancel();if(mode==2)coordinator=nullptr;if(mode==3)coordinator=&other;
                if(mode==4){local.resume(gen);local.request_pause();}
                if(mode==5){e="retained lease revoked";return false;}
                if(mode==6)throw std::runtime_error("lease verifier test throw");
            }return true;
        };
        provider_calls=0;output=stale();
        check(!a::capture(local_guard,proof,output,error)&&clean_failure(output,error)&&calls==point,"EVERY verifier position, including ONLY LAST: resume/cancel/null/switch/stale/false/throw prevents publication");
    }
    for(unsigned mode=0;mode<5;++mode)for(unsigned point=1;point<=2;++point){
        Pause local;coordinator=&local;auto local_guard=guard;local_guard.coordinator=&local;local_guard.generation=local.request_pause();
        local_guard.verify_retained=[](uint64_t,std::string&){return true;};
        provider_action=[&](unsigned call){if(call==point){
            if(mode==0)local.resume(local_guard.generation);if(mode==1)local.cancel();if(mode==2)coordinator=nullptr;if(mode==3)coordinator=&other;
            if(mode==4)throw std::runtime_error("diagnostic provider test throw");
        }};
        provider_calls=0;output=stale();
        check(!a::capture(local_guard,proof,output,error)&&clean_failure(output,error)&&provider_calls==point,"EACH exact provider: revoke/replace/throw prevents further callbacks and publication");
        provider_action={};
    }
    coordinator=&pause;lease_calls=provider_calls=0;
    check(observe(proof)&&output.admitted&&output.raw_count==3&&error.empty(),"successful retry publishes only fresh current census after failed captures");
    output=stale();output.proofs=proof;
    check(a::capture(guard,output.proofs,output,error)&&output.admitted,"proof input alias survives clearing old output");
    pause.resume(generation);output=stale();provider_calls=0;
    check(!a::capture(guard,proof,output,error)&&clean_failure(output,error)&&!provider_calls,"already resumed actual generation rejects before providers");
    g_fxo->clear();coordinator=nullptr;
    std::cout<<"rpcs3-admission-observer: "<<checks<<" checks PASS; real native FXO iterator and 197-family policy; final verifier position="<<final_lease_call<<"\n";
}
