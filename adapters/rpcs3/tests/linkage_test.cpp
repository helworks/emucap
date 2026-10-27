// Included after the exact prepared ppu_linkage_info definition by test-linkage.sh.
#include "emucap_rpcs3_linkage.h"
#include <cstdlib>
#include <iostream>
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return 1;}} // Isolated header environment only.
namespace l=emucap_rpcs3::linkage;
namespace p=emucap_rpcs3::prx;
namespace {
unsigned checks=0,initializer_calls=0;
void check(bool ok,const char* message){++checks;if(!ok){std::cerr<<"FAIL: "<<message<<'\n';std::exit(1);}}
void init(){++initializer_calls;}
void unexpected_init(){++initializer_calls;}
std::uint64_t word(const l::State& state,const std::string& name){
  for(const auto& item:state.words)if(item.first==name)return item.second;
  std::cerr<<"missing field "<<name<<'\n';std::abort();
}
struct Fixture {
  ppu_linkage_info root;
  ppu_static_function f{},other{};
  ppu_static_variable v{};
  u32 storage=0x60000;
  Fixture(){
    auto& fm=root.modules["cellFixture"].functions;
    auto& vm=root.modules["cellFixture"].variables;
    fm[0x100].export_addr=0x10000;fm[0x200].export_addr=0x20000;
    fm[0x100].imports={0x30000,0x30010};fm[0x100].frefss={0x40000,0x40010};
    vm[0x300].export_addr=0x50000;vm[0x300].imports={0x30020,0x30030};
    vm[0x300].frefss={0x40020};
    f.name="debug function";f.index=11;f.flags=3;f.args={"argA","argB"};f.export_addr=&fm[0x100].export_addr;
    other.name="other debug";other.index=12;other.flags=1;other.export_addr=&fm[0x200].export_addr;
    v.name="debug variable";v.var=&storage;v.init=&init;v.size=64;v.align=16;v.flags=7;
    v.addr=0x60000;v.export_addr=&vm[0x300].export_addr;
    fm[0x100].static_func=&f;fm[0x200].static_func=&other;vm[0x300].static_var=&v;
    root.modules["emptyLibrary"];
    root.lib_lock.try_emplace("cellFixture",true);root.lib_lock.try_emplace("notYetLoaded",false);
  }
  bool references(l::References& refs,std::string& error)const{
    return refs.add_function({"cellFixture",0x100,p::ImportKind::function},f,error)&&
      refs.add_function({"cellFixture",0x200,p::ImportKind::function},other,error)&&
      refs.add_variable({"cellFixture",0x300,p::ImportKind::variable},v,error)&&
      refs.add_storage({"cellFixture",0x300,p::ImportKind::variable},storage,error)&&
      refs.add_initializer({"cellFixture",0x300,p::ImportKind::variable},&init,error);
  }
};
void run(){
  Fixture a,b;
  // Native map/set insertion order must not leak into logical words.
  auto& reverse=b.root.modules["cellFixture"].functions.at(0x100);
  reverse.imports.clear();reverse.imports.insert(0x30010);reverse.imports.insert(0x30000);
  reverse.frefss.clear();reverse.frefss.insert(0x40010);reverse.frefss.insert(0x40000);
  b.f.name="different diagnostic label";b.f.args={"different debug names"};
  b.v.name="different variable debug";
  l::References refs,moved;
  std::string error;
  check(a.references(refs,error)&&b.references(moved,error),"register actual native static catalog");
  l::State original{},relocated{},changed{};
  p::References prx_refs;
  const ppu_linkage_info& native=a.root;
  check(l::capture(native,refs,original,prx_refs,error)&&error.empty(),"full actual const native linkage capture");
  check(l::capture(b.root,moved,relocated,error)&&original.words==relocated.words,"relocation/diagnostic labels/order independent");
  check(word(original,"module.count")==2&&word(original,"lock.count")==2,"empty modules and independent lock entries included");
  check(word(original,"module.0.function.0.export")==0x10000&&
        word(original,"module.0.function.0.import.count")==2&&
        word(original,"module.0.variable.0.frefs.0")==0x40020,"all target/import/frefs fields");
  check(word(original,"module.0.variable.0.static_variable.storage.value")==0x60000&&
        word(original,"module.0.variable.0.static_variable.addr")==0x60000,"variable storage and address distinct fields");
  const auto* pi=prx_refs.import(&a.root.modules.at("cellFixture").functions.at(0x100));
  check(pi&&pi->library=="cellFixture"&&pi->nid==0x100&&pi->kind==p::ImportKind::function,"reusable PRX function-node identity");
  pi=prx_refs.import(&a.root.modules.at("cellFixture").variables.at(0x300));
  check(pi&&pi->nid==0x300&&pi->kind==p::ImportKind::variable,"reusable PRX variable-node identity");
  auto perturb=[&](auto&& change,auto&& restore,const char* description){
    change();check(l::capture(native,refs,changed,error),"capture changed logical field");
    check(original.words!=changed.words,description);restore();
  };
  auto& fn=a.root.modules.at("cellFixture").functions.at(0x100);
  auto& var=a.root.modules.at("cellFixture").variables.at(0x300);
  perturb([&]{fn.export_addr+=4;},[&]{fn.export_addr-=4;},"function guest export divergence");
  perturb([&]{var.export_addr+=4;},[&]{var.export_addr-=4;},"variable guest export divergence");
  perturb([&]{fn.imports.insert(0x30040);},[&]{fn.imports.erase(0x30040);},"function import set divergence");
  perturb([&]{fn.frefss.insert(0x40040);},[&]{fn.frefss.erase(0x40040);},"function relocation ref set divergence");
  perturb([&]{var.imports.insert(0x30050);},[&]{var.imports.erase(0x30050);},"variable import set divergence");
  perturb([&]{var.frefss.insert(0x40050);},[&]{var.frefss.erase(0x40050);},"variable frefs preserved even normally empty");
  perturb([&]{a.root.lib_lock.at("cellFixture")=false;},[&]{a.root.lib_lock.at("cellFixture")=true;},"guest library admission lock divergence");
  perturb([&]{a.f.index+=1;},[&]{a.f.index-=1;},"function dispatch index divergence");
  perturb([&]{a.f.flags^=1;},[&]{a.f.flags^=1;},"static HLE flags divergence");
  perturb([&]{a.v.addr+=4;},[&]{a.v.addr-=4;},"static variable address divergence");
  perturb([&]{a.storage+=4;},[&]{a.storage-=4;},"pointed guest address storage divergence");
  perturb([&]{a.v.flags^=1;},[&]{a.v.flags^=1;},"static variable flags divergence");
  perturb([&]{a.v.size+=1;},[&]{a.v.size-=1;},"static variable size divergence");
  perturb([&]{a.v.align+=1;},[&]{a.v.align-=1;},"static variable alignment divergence");
  perturb([&]{fn.static_func=&a.other;},[&]{fn.static_func=&a.f;},"known different logical function target divergence");
  perturb([&]{a.f.export_addr=&var.export_addr;},[&]{a.f.export_addr=&fn.export_addr;},"resolved export backreference target divergence");
  perturb([&]{a.f.export_addr=nullptr;},[&]{a.f.export_addr=&fn.export_addr;},"absent export backreference encoded");
  perturb([&]{fn.static_func=nullptr;},[&]{fn.static_func=&a.f;},"absent static HLE binding encoded");
  const auto import_before=fn.imports,frefs_before=fn.frefss;
  const auto lib_before=a.root.lib_lock.at("cellFixture").load();
  const auto storage_before=a.storage;
  check(l::capture(native,refs,changed,error)&&changed.words==original.words,"repeat const capture stable");
  check(fn.imports==import_before&&fn.frefss==frefs_before&&
        a.root.lib_lock.at("cellFixture").load()==lib_before&&a.storage==storage_before&&
        a.f.export_addr==&fn.export_addr&&a.v.var==&a.storage&&initializer_calls==0,
        "native sets/bools/storage/backrefs untouched and initializers never invoked");
  l::State sentinel=original;
  auto reject=[&](bool ok){check(!ok&&!error.empty()&&sentinel.words==original.words,"unknown reference failure explicit and atomic");};
  l::References empty;
  reject(l::capture(native,empty,sentinel,error));
  l::References no_storage;
  check(no_storage.add_function({"cellFixture",0x100,p::ImportKind::function},a.f,error)&&
        no_storage.add_function({"cellFixture",0x200,p::ImportKind::function},a.other,error)&&
        no_storage.add_variable({"cellFixture",0x300,p::ImportKind::variable},a.v,error),"catalog descriptors alone register");
  reject(l::capture(native,no_storage,sentinel,error));
  fn.static_func=reinterpret_cast<ppu_static_function*>(std::uintptr_t{1});
  reject(l::capture(native,refs,sentinel,error));fn.static_func=&a.f;
  var.static_var=reinterpret_cast<ppu_static_variable*>(std::uintptr_t{1});
  reject(l::capture(native,refs,sentinel,error));var.static_var=&a.v;
  a.f.export_addr=reinterpret_cast<const u32*>(std::uintptr_t{1});
  reject(l::capture(native,refs,sentinel,error));a.f.export_addr=&fn.export_addr;
  a.v.export_addr=reinterpret_cast<const u32*>(std::uintptr_t{1});
  reject(l::capture(native,refs,sentinel,error));a.v.export_addr=&var.export_addr;
  a.v.var=reinterpret_cast<u32*>(std::uintptr_t{1});
  reject(l::capture(native,refs,sentinel,error));a.v.var=&a.storage;
  a.v.init=&unexpected_init;
  reject(l::capture(native,refs,sentinel,error));a.v.init=&init;
  check(initializer_calls==0,"unknown initializer also never called");
  check(!refs.add_function({"other",0x100,p::ImportKind::function},a.f,error),"ambiguous static function identity rejected");
  check(!refs.add_variable({"cellFixture",0x300,p::ImportKind::function},a.v,error),"wrong typed identity rejected");
  check(!refs.add_function({"cellFixture",0x100,p::ImportKind::function},b.f,error),"duplicate logical function identity rejected");
  check(!refs.add_storage({"cellFixture",0x300,p::ImportKind::variable},b.storage,error),"ambiguous variable storage rejected");
  check(!refs.add_initializer({"cellFixture",0x300,p::ImportKind::variable},&unexpected_init,error),"ambiguous initializer association rejected");
  p::References conflict;
  check(conflict.add_import(&fn,{"wrong",0x100,p::ImportKind::function},error),"seed conflicting caller reference");
  reject(l::capture(native,refs,sentinel,conflict,error));
  const auto* retained=conflict.import(&fn);
  check(retained&&retained->library=="wrong"&&!conflict.import(&var),"node-ref output unchanged after failed combined capture");
  check(!l::register_nodes(native,conflict,error)&&!conflict.import(&var),"standalone registration failure also atomic");
  ppu_linkage_info blank;
  check(l::capture(blank,empty,changed,error)&&word(changed,"module.count")==0&&word(changed,"lock.count")==0,
        "known empty initialized linkage distinct from aggregate absent FXO");
}
} // namespace
int main(){run();std::cout<<"rpcs3_linkage_native: "<<checks<<" checks PASS (actual pinned linkage/static descriptor objects)\n";}
