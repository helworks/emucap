// The production individual projection engine + producer retained callback.
// Real Gate/IDM shared lock; typed-reader stand-ins are NOT Native SDK proof.
#include "native_lifecycle.h"
#include "fxo_lifecycle_gate.h"
#include <cstdlib>
#include <iostream>
#include <shared_mutex>
#include <stdexcept>
using namespace emucap_rpcs3;
namespace l=lifecycle_state;
namespace {
unsigned checks=0,reads[3]{};
unsigned provider_calls[3]{};
bool revoke_provider=false,throw_provider=false,block_fs=false;
int container=0,descriptors[6]{},objects[3]{};
fxo_lifecycle::Gate gate;
void check(bool yes){++checks;if(!yes){std::cerr<<"individual check failed "<<checks<<'\n';std::abort();}}
void destroy(void*) noexcept {check(false);}
bool read_tag(const void* p,std::span<const l::ContainerRef>,l::Words& out,std::string&) {
  ++reads[0];if(p)out={{"saved",1},{"loaded",0}};else out.clear();return true;
}
bool read_raw(const void*,std::span<const l::ContainerRef>,l::Words& out,std::string&) {
  ++reads[1];out.clear();return true;
}
bool read_fs(const void* p,std::span<const l::ContainerRef>,l::Words& out,std::string&) {
  ++reads[2];if(block_fs)return false;
  if(p)out={{"id",0},{"cap",7},{"used",3}};else out.clear();return true;
}
auto p1()->std::array<l::Binding,2> {
  ++provider_calls[0];std::string error;
  if(revoke_provider)check(gate.revoke(&container,error));
  if(throw_provider)throw std::runtime_error("provider");
  return {{{l::Family::save_lv2_tag,"save_lv2_tag",&descriptors[0],destroy,read_tag},
           {l::Family::save_lv2_tag,"save_lv2_tag",&descriptors[1],destroy,read_tag}}};
}
auto p2()->std::array<l::Binding,2> {
  ++provider_calls[1];
  return {{{l::Family::raw_spu_cleanup,"raw_spu_cleanup",&descriptors[2],destroy,read_raw},
           {l::Family::raw_spu_cleanup,"raw_spu_cleanup",&descriptors[3],destroy,read_raw}}};
}
auto p3()->std::array<l::Binding,2> {
  ++provider_calls[2];
  return {{{l::Family::default_sys_fs_container,"default_sys_fs_container",&descriptors[4],destroy,read_fs},
           {l::Family::default_sys_fs_container,"default_sys_fs_container",&descriptors[5],destroy,read_fs}}};
}
template<class Cut> void root_envelope(const Cut& actual,const observe::Partial& source,
                                      const l::Individual& values,unsigned mutation) {
  auto captured=source;captured.capture_complete=true;captured.lifecycle=values;
  const uint64_t generation=captured.capture_generation;const auto* cut=&actual;
  std::string error;
  const std::function<bool()> frozen=[&] {
    if(mutation==0)++captured.lifecycle->families[0].origin.serial;
    else captured.lifecycle->families[1].outcome=l::Outcome::captured;
    return true;
  };
  using native_root::validate_exact_origin;
#include "actual-root-retained.inc"
  check(!retained());check(!retained());
}
void run() {
  std::string error;check(gate.bind(&container,error));
  auto reader=gate.try_read(&container,error);check(reader&&reader->valid());
  std::shared_mutex mutex;std::shared_lock idm(mutex);
  native_root::IdentityCut cut(5,17,*reader,idm);
  observe::Partial source;source.capture_generation=5;source.capture_serial=17;
  source.exact_identity_complete=true;source.identity_origin=cut.origin();
  const l::Origin origin{5,17,source.identity_origin.reader,source.identity_origin.idm_lock};
  auto held=native_lifecycle::retain_capture(cut,source,[]{return true;});
  std::vector<l::Binding> bindings;
  std::array<l::Reader,3> readers{read_tag,read_raw,read_fs};
  for(unsigned i=0;i<3;++i)for(unsigned form=0;form<2;++form) {
    auto family=static_cast<l::Family>(i+1);
    bindings.push_back({family,l::family_name(family),&descriptors[i*2+form],destroy,readers[i]});
  }
  std::vector<l::Entry> entries;
  for(unsigned i=0;i<3;++i)entries.push_back({bindings[i*2].native_name,bindings[i*2].descriptor,destroy,&objects[i]});
  l::Individual out;
  check(l::project_individual(entries,bindings,origin,{},held,{},out,error));
  check(out.families.size()==3&&reads[0]+reads[1]+reads[2]==0);
  for(const auto& row:out.families)check(row.presence_known&&row.present&&
    row.outcome==l::Outcome::unsupported&&row.words.empty()&&!row.reason.empty()&&row.origin==origin);
  const l::VerifyDependencies class2=[](l::Family f,bool,uint64_t,std::string& why) {
    if(f==l::Family::save_lv2_tag||f==l::Family::default_sys_fs_container)return true;
    why="fixture does not own this writer";return false;
  };
  check(l::project_individual(entries,bindings,origin,{},held,class2,out,error));
  check(reads[0]==1&&reads[1]==0&&reads[2]==1);
  check(out.families[0].outcome==l::Outcome::captured&&out.families[0].words==l::Words{
    {"present",1},{"saved",1},{"loaded",0}});
  check(out.families[1].outcome==l::Outcome::unsupported&&out.families[2].words==l::Words{
    {"present",1},{"id",0},{"cap",7},{"used",3}});
  root_envelope(cut,source,out,0);root_envelope(cut,source,out,1);
  block_fs=true;
  check(l::project_individual(entries,bindings,origin,{},held,class2,out,error));
  check(out.families[0].outcome==l::Outcome::captured&&
        out.families[2].outcome==l::Outcome::unsupported&&out.families[2].words.empty());
  block_fs=false;
  const std::array<l::Provider,3> providers{p1,p2,p3};
  std::vector<l::Binding> collected;
  check(l::collect_individual_providers(providers,origin,held,collected,error)&&collected.size()==6);
  throw_provider=true;provider_calls[1]=provider_calls[2]=0;
  check(!l::collect_individual_providers(providers,origin,held,collected,error)&&collected.empty());
  check(provider_calls[1]==0&&provider_calls[2]==0);throw_provider=false;
  entries.erase(entries.begin());
  check(l::project_individual(entries,bindings,origin,{},held,class2,out,error));
  check(!out.families[0].present&&out.families[0].outcome==l::Outcome::absent&&
        out.families[0].words==l::Words{{"present",0}}&&out.families.size()==3);
  auto stale=origin;stale.serial=16;
  check(!l::project_individual(entries,bindings,stale,{},held,class2,out,error)&&out.families.empty());
  auto foreign=gate.try_read(&container,error);check(foreign&&foreign->valid());
  native_root::IdentityCut foreign_cut(5,17,*foreign,idm);
  auto foreign_held=native_lifecycle::retain_capture(foreign_cut,source,[]{return true;});
  check(!l::project_individual(entries,bindings,origin,{},foreign_held,class2,out,error));foreign.reset();
  auto bad=bindings;bad[1].descriptor=bad[0].descriptor;
  check(!l::project_individual(entries,bad,origin,{},held,class2,out,error)&&out.families.empty());
  // Class verifier revokes but returns true: NO Native reader may execute.
  const auto before=reads[0]+reads[1]+reads[2];
  check(!l::project_individual(entries,bindings,origin,{},held,[&](l::Family,bool,uint64_t,std::string&) {
    check(gate.revoke(&container,error));return true;
  },out,error));
  check(out.families.empty()&&reads[0]+reads[1]+reads[2]==before&&gate.state().readers==1);
  reader.reset();check(gate.reopen(&container,error));
  reader=gate.try_read(&container,error);check(reader&&reader->valid());
  // Each ACTUAL provider call is bracketed; no next provider after revocation.
  native_root::IdentityCut provider_cut(5,18,*reader,idm);
  source.capture_serial=18;source.identity_origin=provider_cut.origin();
  auto provider_held=native_lifecycle::retain_capture(provider_cut,source,[]{return true;});
  l::Origin provider_origin{5,18,source.identity_origin.reader,source.identity_origin.idm_lock};
  revoke_provider=true;provider_calls[1]=provider_calls[2]=0;
  check(!l::collect_individual_providers(providers,provider_origin,provider_held,collected,error));
  check(collected.empty()&&provider_calls[1]==0&&provider_calls[2]==0&&gate.state().readers==1);
  reader.reset();check(gate.reopen(&container,error));revoke_provider=false;
  reader=gate.try_read(&container,error);check(reader&&reader->valid());
  native_root::IdentityCut final_cut(5,18,*reader,idm);
  source.capture_serial=18;source.identity_origin=final_cut.origin();
  l::Origin final_origin{5,18,source.identity_origin.reader,source.identity_origin.idm_lock};
  unsigned families_verified=0,after_last=0;
  auto final_held=native_lifecycle::retain_capture(final_cut,source,[&] {
    if(families_verified==3&&++after_last==2)check(gate.revoke(&container,error));
    return true;
  });
  check(!l::project_individual(entries,bindings,final_origin,{},final_held,
    [&](l::Family,bool,uint64_t,std::string&) {++families_verified;return false;},out,error));
  check(out.families.empty()&&gate.state().readers==1&&!reader->valid());
}
}
int main(){run();std::cout<<"individual lifecycle "<<checks<<" checks PASS (portable producer/transaction contracts only)\n";}
