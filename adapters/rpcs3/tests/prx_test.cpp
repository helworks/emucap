#include "stdafx.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include "emucap_rpcs3_prx.h"
#include <cstdlib>
#include <iostream>

// Isolated header fixture: no Emu/VM/serializer/lifecycle operations are linked.
// Only native inline constructors and the const helper are exercised.
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid(){return 1;} } // Test-only native header initializer.
namespace p = emucap_rpcs3::prx;
namespace {
unsigned checks=0;
void check(bool ok,const char* text) {
  ++checks;
  if(!ok){std::cerr<<"FAIL: "<<text<<'\n';std::exit(1);}
}
std::uint64_t word(const p::State& state,const std::string& key) {
  for(const auto& [name,value]:state.words)if(name==key)return value;
  std::cerr<<"missing field "<<key<<'\n';std::abort();
}
bool equal(const p::State& a,const p::State& b) {
  return a.guest_id==b.guest_id && a.words==b.words;
}
const ppu_module<lv2_obj>& base(const lv2_prx& m){return m;}
ppu_module<lv2_obj>& base(lv2_prx& m){return m;}
void setup(lv2_prx& m,void* backing,void* import_a,void* import_b,lv2_prx& parent) {
  m.exists=1;m.state=2;m.hle_data=0x70000;
  for(unsigned i=0;i<20;++i)m.sha1[i]=static_cast<uchar>(i+128);
  m.name="libfixture.sprx";m.path="/native/root/libfixture.sprx";m.offset=-17;
  m.start.set(0x10010);m.stop.set(0x10020);m.prologue.set(0x10030);
  m.epilogue.set(0x10040);m.exit.set(0x10050);
  std::memcpy(m.module_info_name,"guest-fixture",13);
  m.module_info_name[27]=static_cast<char>(0xff);
  m.module_info_version[0]=3;m.module_info_version[1]=7;
  m.module_info_attributes=0xa123;
  m.specials.emplace(99,0x20000);m.specials.emplace(1,0x20010);
  m.imports_start=0x10100;m.imports_end=0x10200;
  m.exports_start=0x10200;m.exports_end=0x10300;
  m.m_loaded_flags=std::string("\0\x80\1",3);
  m.m_external_loaded_flags=std::string("\1\0\xff",3);
  m.segs.push_back({0x10000,0x1000,1,5,0x800,backing});
  m.secs.push_back({0x10010,0x20,1,4,0,nullptr}); // Actual loader uses metadata-only sections.
  m.relocs.push_back({0x10020,1,0x1122334455667788ULL});
  m.relocs.push_back({0x10030,2,0x8877665544332211ULL});
  m.applied_patches={0x10040,0x10050};
  m.addr_to_seg_index.emplace(0x10000,0);
  m.parent=&base(parent);
  m.local_bounds={0x10000,0x11000};
  m.jit_bounds=std::make_shared<std::pair<u32,u32>>(0x10010,0x10090);
  m.imports.emplace(0x10110,import_a);m.imports.emplace(0x10120,import_b);
  m.is_relocatable=true;
  m.stub_addr_to_constant_state_of_registers[0x10060].push_back({{1},17});
}
void references(p::References& refs,const lv2_prx& parent,void* backing,void* import_a,void* import_b) {
  std::string error;
  check(refs.add_module(0x23000200,base(parent),error),"register parent module base");
  check(refs.add_memory(backing,0x10000,0x1000,error),"register verified guest backing");
  check(refs.add_path("/native/root/libfixture.sprx","vfs:/dev_flash/sys/external/libfixture.sprx",error),"register logical VFS identity");
  check(refs.add_import(import_a,{"cellFixture",0x1234,p::ImportKind::function},error),"register function linkage identity");
  check(refs.add_import(import_b,{"cellFixture",0x5678,p::ImportKind::variable},error),"register variable linkage identity");
}
void run() {
  std::array<unsigned char,0x1000> backing{}, relocated_backing{};
  int ia=0,ib=0,ra=0,rb=0;
  lv2_prx module, relocated, parent, moved_parent;
  setup(module,backing.data(),&ia,&ib,parent);
  setup(relocated,relocated_backing.data(),&ra,&rb,moved_parent);
  p::References refs,moved_refs;
  references(refs,parent,backing.data(),&ia,&ib);
  references(moved_refs,moved_parent,relocated_backing.data(),&ra,&rb);
  // Different insertion order and host source path preserve the same guest identity.
  relocated.specials.clear();relocated.specials.emplace(1,0x20010);relocated.specials.emplace(99,0x20000);
  relocated.imports.clear();relocated.imports.emplace(0x10120,&rb);relocated.imports.emplace(0x10110,&ra);
  relocated.path="/other/operator/root/libfixture.sprx";
  std::string error;
  check(moved_refs.add_path(relocated.path,"vfs:/dev_flash/sys/external/libfixture.sprx",error),"register relocated path identity");
  p::State original{},other{},changed{};
  const lv2_prx& cm=module;
  check(p::capture(0x23000100,cm,refs,original,error)&&error.empty(),"actual const native PRX capture");
  check(p::capture(0x23000100,relocated,moved_refs,other,error),"relocated native capture");
  check(equal(original,other),"native relocation/order/hostpath independent equality");
  check(word(original,"module.attributes")==0xa123 && word(original,"sha1.0")==128,"native endian attributes and SHA1");
  check(word(original,"loaded_flags.1")==128 && word(original,"external_loaded_flags.2")==255,"signed char flag bytes preserved");
  check(word(original,"module.name.27")==255 && word(original,"start")==0x10010,"all fixed module name bytes and guest entry");
  check(word(original,"parent.id")==0x23000200 && word(original,"segment.0.backing.guest")==0x10000,"logical parent/backing resolution");
  check(word(original,"special.0.nid")==1 && word(original,"special.1.nid")==99,"specials canonicalized");
  check(word(original,"import.0.stub")==0x10110 && word(original,"import.1.kind")==2,"imports sorted and typed");
  auto perturb=[&](auto&& change,auto&& restore,const char* text) {
    change();check(p::capture(0x23000100,cm,refs,changed,error),"capture after logical perturbation");
    check(!equal(original,changed),text);restore();
  };
  perturb([&]{module.state=3;},[&]{module.state=2;},"lifecycle state divergence");
  perturb([&]{module.exists=2;},[&]{module.exists=1;},"existence divergence");
  perturb([&]{module.sha1[19]^=1;},[&]{module.sha1[19]^=1;},"SHA1 divergence");
  perturb([&]{module.module_info_attributes=0xa122;},[&]{module.module_info_attributes=0xa123;},"module attributes divergence");
  perturb([&]{module.module_info_version[1]^=1;},[&]{module.module_info_version[1]^=1;},"module version divergence");
  perturb([&]{module.stop.set(0x10024);},[&]{module.stop.set(0x10020);},"guest entry divergence");
  perturb([&]{module.hle_data^=4;},[&]{module.hle_data^=4;},"HLE guest data address divergence");
  perturb([&]{module.specials[99]^=4;},[&]{module.specials[99]^=4;},"special entry divergence");
  perturb([&]{module.exports_end+=4;},[&]{module.exports_end-=4;},"export bounds divergence");
  perturb([&]{module.imports_start+=4;},[&]{module.imports_start-=4;},"import bounds divergence");
  perturb([&]{module.m_loaded_flags[1]^=1;},[&]{module.m_loaded_flags[1]^=1;},"loaded export flags divergence");
  perturb([&]{module.m_external_loaded_flags[2]^=1;},[&]{module.m_external_loaded_flags[2]^=1;},"external loaded flags divergence");
  perturb([&]{module.segs[0].flags^=2;},[&]{module.segs[0].flags^=2;},"segment flags divergence");
  perturb([&]{module.segs[0].filesz+=4;},[&]{module.segs[0].filesz-=4;},"segment file size divergence");
  perturb([&]{module.secs[0].type+=1;},[&]{module.secs[0].type-=1;},"section metadata divergence");
  perturb([&]{module.relocs[0].data^=1;},[&]{module.relocs[0].data^=1;},"relocation payload divergence");
  perturb([&]{std::swap(module.relocs[0],module.relocs[1]);},[&]{std::swap(module.relocs[0],module.relocs[1]);},"relocation order retained");
  perturb([&]{module.offset=-18;},[&]{module.offset=-17;},"file offset divergence");
  perturb([&]{module.applied_patches[0]+=4;},[&]{module.applied_patches[0]-=4;},"patch metadata divergence");
  perturb([&]{module.local_bounds.first+=4;},[&]{module.local_bounds.first-=4;},"local guest bounds divergence");
  perturb([&]{module.jit_bounds->second+=4;},[&]{module.jit_bounds->second-=4;},"logical JIT bounds divergence");
  perturb([&]{module.is_relocatable=false;},[&]{module.is_relocatable=true;},"relocatability divergence");
  perturb([&]{module.stub_addr_to_constant_state_of_registers[0x10060][0].second^=1;},
          [&]{module.stub_addr_to_constant_state_of_registers[0x10060][0].second^=1;},"stub constant metadata divergence");
  perturb([&]{module.stub_addr_to_constant_state_of_registers[0x10060][0].first.mask^=2;},
          [&]{module.stub_addr_to_constant_state_of_registers[0x10060][0].first.mask^=2;},"stub register mask divergence");
  lv2_prx alternate_parent;
  check(refs.add_module(0x23000300,base(alternate_parent),error),"register alternate logical parent");
  perturb([&]{module.parent=&base(alternate_parent);},[&]{module.parent=&base(parent);},"resolved parent guest ID divergence");
  int alternate_import=0;
  check(refs.add_import(&alternate_import,{"cellFixture",0x1235,p::ImportKind::function},error),"register alternate import identity");
  perturb([&]{module.imports[0x10110]=&alternate_import;},[&]{module.imports[0x10110]=&ia;},"resolved import NID divergence");
  check(refs.add_path("/native/other","vfs:/dev_flash/sys/external/other.sprx",error),"register alternate guest file identity");
  perturb([&]{module.path="/native/other";},[&]{module.path="/native/root/libfixture.sprx";},"guest VFS identity divergence");
  module.allocations.emplace_back(backing.data(),[](void*){});
  const auto owners_before=module.allocations.front().use_count();
  check(p::capture(0x23000100,cm,refs,changed,error)&&!equal(original,changed)&&
        word(changed,"allocation.0.guest")==0x10000&&word(changed,"allocation.0.size")==0x1000,
        "allocation resolves through verified guest backing");
  check(module.allocations.front().use_count()==owners_before,"allocation refcount untouched");
  module.allocations.clear();
  // Compiler cache/hints are not guest module state. Their omission is explicit.
  module.cache="/private/compiler/cache";module.attr+=ppu_attr::no_size;
  module.funcs.push_back({0x10000,0x10080,64});module.excluded_funcs.push_back(0x10060);
  check(p::capture(0x23000100,cm,refs,changed,error)&&equal(original,changed),"declared compiler cache/hints excluded");
  // Every captured field and queue/map must remain untouched by observation.
  const auto specials_before=module.specials;
  const auto imports_before=module.imports;
  const auto refcount_before=module.jit_bounds.use_count();
  const auto backing_before=backing;
  check(p::capture(0x23000100,cm,refs,changed,error)&&equal(original,changed),"repeat native const capture stable");
  check(module.state.load()==2 && module.exists.load()==1 && module.parent==&base(parent) &&
        module.specials==specials_before && module.imports==imports_before &&
        module.jit_bounds.use_count()==refcount_before && backing==backing_before &&
        module.segs[0].ptr==backing.data() && module.offset==-17 && module.start.addr()==0x10010 &&
        module.m_loaded_flags==std::string("\0\x80\1",3),"capture leaves native objects/bytes/maps/refcounts untouched");
  p::State sentinel=original;
  auto reject=[&](bool ok){check(!ok&&!error.empty()&&equal(original,sentinel),"explicit unsupported failure is atomic");};
  p::References none;
  reject(p::capture(0x23000100,cm,none,sentinel,error));
  auto* saved_parent=module.parent;module.parent=reinterpret_cast<decltype(module.parent)>(std::uintptr_t{1});
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.parent=saved_parent;
  module.imports[0x10110]=reinterpret_cast<void*>(std::uintptr_t{1});
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.imports[0x10110]=&ia;
  module.path="/unknown/absolute/host/path";
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.path="/native/root/libfixture.sprx";
  module.segs[0].ptr=reinterpret_cast<void*>(std::uintptr_t{1});
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.segs[0].ptr=backing.data();
  module.segs[0].addr+=4;
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.segs[0].addr-=4;
  module.segs[0].size=0x1001;
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.segs[0].size=0x1000;
  reject(p::capture(0,cm,refs,sentinel,error));
  module.allocations.emplace_back(reinterpret_cast<void*>(std::uintptr_t{1}),[](void*){});
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.allocations.clear();
  module.addr_to_seg_index[0x10000]=1;
  reject(p::capture(0x23000100,cm,refs,sentinel,error));module.addr_to_seg_index[0x10000]=0;
  module.state=6;reject(p::capture(0x23000100,cm,refs,sentinel,error));module.state=2;
  check(!refs.add_path("bad","/native/absolute",error),"untagged host path is not a VFS identity");
  check(!refs.add_module(0x23000201,base(parent),error),"ambiguous parent reference rejected");
  check(!refs.add_import(&ia,{"other",0x1234,p::ImportKind::function},error),"ambiguous import reference rejected");
  check(!refs.add_memory(backing.data(),0x10010,0x1000,error),"ambiguous backing reference rejected");
  check(!refs.add_memory(&ia,0xfffffff0u,32,error),"guest memory registration overflow rejected");
  check(!refs.add_import(&alternate_import,{"cellFixture",0x1235,static_cast<p::ImportKind>(99)},error),"unknown linkage kind rejected");
  check(!refs.add_module(0,base(parent),error),"missing parent guest ID rejected");
  std::vector<p::State> states={original,other};
  check(!p::canonicalize(states,error)&&equal(states[0],original),"duplicate module ID rejection atomic");
  states[0].guest_id=0x23000300;
  check(p::canonicalize(states,error)&&states[0].guest_id==0x23000100,"modules sorted by guest ID");
  lv2_prx empty;
  check(p::capture(0x23000400,empty,none,changed,error),"actual default object and absent metadata representable");
  check(word(changed,"path.present")==0&&word(changed,"parent.id")==0,"absent is distinct from unknown present reference");
}
} // namespace
int main(){run();std::cout<<"rpcs3_prx_native: "<<checks<<" checks PASS (actual pinned lv2_prx objects)\n";}
