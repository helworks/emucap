#include "emucap_rpcs3_fxo_admission.h"
#include <cstdlib>
#include <iostream>
namespace a=emucap_rpcs3::fxo_admission;
namespace {unsigned checks=0;void check(bool ok,const char* what){++checks;if(!ok){std::cerr<<what<<'\n';std::exit(1);}}}
// These receipts are synthetic policy fixtures, NOT Native class/lifetime proof.
int raw_policy_fixture() {
  constexpr std::string_view family="raw_spu_cleanup";
  constexpr uint64_t generation=7;
  std::string error;
  std::vector<std::string_view> census={family};
  std::vector<a::Receipt> proofs={{family,generation,7,true}};
  check(a::classify(family).kind==a::Kind::projected,"Raw class is conditionally eligible in inventory policy");
  check(a::admit(a::pin,census,proofs,generation,error)&&error.empty(),"synthetic seven-word fixture passes shape policy ONLY; not Native proof");
  for(uint64_t words:{1,6,8}) {
    proofs={{family,generation,words,true}};
    check(!a::admit(a::pin,census,proofs,generation,error)&&error.find("exactly seven words")!=error.npos,
          "forged complete current-generation Raw receipt with 1/6/8 words rejects");
  }
  check(!a::admit(a::pin,census,{},generation,error),"Raw census name alone is not a receipt");
  for(unsigned fault=0;fault<4;++fault) {
    proofs={{family,generation,7,true}};
    if(fault==0)proofs[0].complete=false;
    if(fault==1)proofs[0].generation=generation-1;
    if(fault==2)proofs[0].generation=0;
    if(fault==3)proofs[0].words=0;
    check(!a::admit(a::pin,census,proofs,generation,error),"incomplete/stale/zero Raw fixtures reject");
  }
  proofs={{family,generation,7,true},{family,generation,7,true}};
  check(!a::admit(a::pin,census,proofs,generation,error),"duplicate Raw receipt rejects");
  proofs.resize(1);census={family,family};
  check(!a::admit(a::pin,census,proofs,generation,error),"duplicate initialized Raw census rejects");
  census={family};
  check(!a::admit("wrong-pin",census,proofs,generation,error),"Raw receipt cannot override wrong source pin");
  check(!a::admit(a::pin,census,proofs,0,error),"Raw receipt cannot create a frozen generation");
  for(auto name:{"raw_spu_cleanup ","Raw_spu_cleanup","raw_spu_cleanup::alias","logged_t","raw_spu_cleanup_new"}) {
    census={name};proofs={{name,generation,7,true}};
    check(a::classify(name).kind==a::Kind::unknown&&!a::admit(a::pin,census,proofs,generation,error),"alias/raw-name/unknown cannot impersonate exact Raw family");
  }
  unsigned unreviewed=0;
  for(const auto& rule:a::catalog())if(rule.kind==a::Kind::unreviewed) {
    ++unreviewed;census={family,rule.family};proofs={{family,generation,7,true},{rule.family,generation,7,true}};
    check(!a::admit(a::pin,census,proofs,generation,error)&&error.find(std::string(rule.family)+": unreviewed initialized FXO")!=error.npos,
          "Raw eligibility cannot bless any other unreviewed family with forged proof");
  }
  check(unreviewed==87,"exactly the other 87 families remain unreviewed");
  std::cout<<"raw-policy-prototype: "<<checks<<" focused checks PASS; synthetic fixtures only, no Native capability\n";
  return 0;
}
int main(int argc,char** argv) {
  if(argc==2&&std::string_view(argv[1])=="--raw-policy")return raw_policy_fixture();
  if(argc>1){for(const auto& rule:a::catalog())std::cout<<rule.family<<'\n';return 0;}
  std::string error;
  std::vector<std::string_view> census={"ppu_linkage_info"};
  std::vector<a::Receipt> proofs={{"ppu_linkage_info",7,10,true}};
  check(a::admit(a::pin,census,proofs,7,error)&&error.empty(),"exact covered family with current proof");
  check(!a::admit(a::pin,census,{},7,error)&&error.find("ppu_linkage_info")!=error.npos,"missing projection rejects");
  proofs[0].generation=6;check(!a::admit(a::pin,census,proofs,7,error),"stale proof rejects");
  proofs[0].generation=7;proofs[0].words=0;check(!a::admit(a::pin,census,proofs,7,error),"zero placeholder rejects");
  proofs[0].words=10;proofs[0].complete=false;check(!a::admit(a::pin,census,proofs,7,error),"incomplete proof rejects");
  proofs[0].complete=true;
  for(const auto& rule:a::catalog()) {
    census={rule.family};proofs={{rule.family,7,rule.family=="raw_spu_cleanup"?7u:11u,true}};
    const bool ok=a::admit(a::pin,census,proofs,7,error);
    check(ok==(rule.kind==a::Kind::projected||rule.kind==a::Kind::host_diagnostic||rule.kind==a::Kind::typed_diagnostic),"every exact catalog rule obeys closed policy");
  }
  for(auto name:{"spu_group_log_state_t","sysutil_cb_manager","ppu_function_manager","ppu_far_jumps_t","page_fault_event_entries","page_fault_notification_entries","loaded_npdrm_keys","main_ppu_module<lv2_obj>","sys_memory_address_table","sys_vm_global_t","ppu_toc_manager","ppu_patch_block_registry_t","prx_names_table","bgm_manager"}) {
    census={name};proofs={{name,7,22,true}};
    check(a::classify(name).kind==a::Kind::projected&&a::admit(a::pin,census,proofs,7,error),"reviewed live native family requires its typed frozen capture receipt");
    check(!a::admit(a::pin,census,{},7,error),"known family alone cannot replace typed capture");
  }
  // These exact typed families were captured in two fresh static-profile
  // processes. Their names alone, or a partial aggregate, remain insufficient.
  for(auto name:{"ppu_interpreter_rt","spu_interpreter_rt","spu_cache","named_thread<spu_llvm>","named_thread<cpu_prof>","named_thread<gdb_thread>","jit_core_allocator","(anonymous namespace)::jit_module_manager","spu_limits_t","disable_precomp_t"}) {
    census={name};proofs={{name,7,22,true}};
    check(a::classify(name).kind==a::Kind::projected&&a::admit(a::pin,census,proofs,7,error),"actual typed runtime family is eligible with its complete current receipt");
    check(!a::admit(a::pin,census,{},7,error),"runtime family requires actual profile/birth/typed capture proof");
    proofs[0].complete=false;check(!a::admit(a::pin,census,proofs,7,error),"partial runtime capture rejects");
    proofs[0].complete=true;proofs[0].generation=6;check(!a::admit(a::pin,census,proofs,7,error),"stale runtime birth/capture receipt rejects");
    proofs[0].generation=7;proofs[0].words=0;check(!a::admit(a::pin,census,proofs,7,error),"runtime placeholders reject");
  }
  // The integrated private profile captured these own fields in two fresh
  // processes. Each still needs its OWN successful typed capture and retained
  // writer/lifetime proof; the complete backend witness remains partial.
  for(auto name:{"gcm_config","avconf_manager","rsx::avconf","cell_resc_manager","libio_sys_config","system_sw_version","board_storage","game_exec_data","sceNpEulaCallbacksRegistered","current_trophy_name","thread_index_allocator","service_event_id"}) {
    census={name};proofs={{name,7,22,true}};
    check(a::classify(name).kind==a::Kind::projected&&a::admit(a::pin,census,proofs,7,error),"reviewed live own-field family requires its individual complete typed receipt");
    check(!a::admit(a::pin,census,{},7,error),"own-field family name alone cannot prove writers, lifetimes or capture");
    proofs[0].complete=false;check(!a::admit(a::pin,census,proofs,7,error),"partial own-field receipt rejects");
    proofs[0].complete=true;proofs[0].generation=6;check(!a::admit(a::pin,census,proofs,7,error),"stale own-field receipt rejects");
    proofs[0].generation=7;proofs[0].words=0;check(!a::admit(a::pin,census,proofs,7,error),"own-field zero placeholders reject");
  }
  for(auto name:{"named_thread<watchdog_t>","vfs_manager","pad_info","usio_memory","named_thread<usb_handler_thread>","named_thread<lv2_timer_thread>","rsx::vblank_thread"}) {
    census={name};proofs={{name,7,22,true}};
    check(!a::admit(a::pin,census,proofs,7,error),"unreviewed native family cannot be blessed by a generic receipt");
  }
  for(auto name:{"socket_raw_logging<raw_bind>","socket_raw_logging<raw_select>","log_t","last_reported_memory_stats"}) {
    census={name};check(a::admit(a::pin,census,{},7,error),"source-proven diagnostic only");
  }
  for(auto name:{"putllc16_statistics_t","rchcnt_statistics_t","reduced_statistics_t","named_thread<ppu_syscall_usage>","named_thread<perf_monitor>"}) {
    census={name};check(a::classify(name).kind==a::Kind::host_diagnostic&&a::admit(a::pin,census,{},7,error),"reviewed counters and logging workers have no guest consumers");
  }
  census={"named_thread<cpu_prof>"};
  check(!a::admit(a::pin,census,{},7,error),"profiler cannot be excluded as a diagnostic without actual disabled-from-birth typed proof");
  for(auto name:{"cellNetCtl.logged_t","nv4097.logged_t"}) {
    census={name};proofs={{name,7,4,true}};
    check(a::classify(name).kind==a::Kind::typed_diagnostic,"colliding local types require typed recognition");
    check(!a::admit(a::pin,census,{},7,error),"canonical tag alone does not prove diagnostic identity");
    check(a::admit(a::pin,census,proofs,7,error),"actual typed diagnostic receipt accepted");
    proofs[0].generation=6;check(!a::admit(a::pin,census,proofs,7,error),"stale typed diagnostic receipt rejects");
  }
  for(auto name:{"logged_t","socket_raw_logging<newtype>","id_manager::id_map<newtype>","named_thread<newtype>","new_idle_cache","ppu_linkage_info ",""}) {
    census={name};proofs={{name,7,11,true}};
    check(a::classify(name).kind==a::Kind::unknown&&!a::admit(a::pin,census,proofs,7,error),"unknown/default rejects even with receipt");
  }
  census={"log_t","log_t"};check(!a::admit(a::pin,census,{},7,error),"duplicate census rejects ambiguous identity");
  census={"ppu_linkage_info"};proofs={{"ppu_linkage_info",7,11,true},{"ppu_linkage_info",7,12,true}};
  check(!a::admit(a::pin,census,proofs,7,error),"duplicate receipt rejects");
  check(!a::admit("wrong-pin",{}, {},7,error),"wrong source pin rejects");
  check(!a::admit(a::pin,{}, {},0,error),"missing frozen generation rejects");
  census={"sysutil_cb_manager","spu_group_log_state_t"};
  check(!a::admit(a::pin,census,{},7,error)&&error.find(census[0])!=error.npos&&error.find(census[1])!=error.npos,"all missing coverage named explicitly");
  auto first=error;std::reverse(census.begin(),census.end());
  check(!a::admit(a::pin,census,{},7,error)&&error==first,"canonical missing coverage independent of enumeration order");
  std::cout<<"rpcs3_fxo_admission: "<<checks<<" checks PASS; catalog="<<a::catalog().size()<<'\n';
}
