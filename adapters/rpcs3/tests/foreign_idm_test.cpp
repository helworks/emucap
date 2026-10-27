// Included after the exact native HeapInfo definition by test-foreign-idm.sh.
#include "Emu/IdManager.h"
#include "Emu/Cell/ErrorCodes.h"
#include "Emu/Cell/lv2/sys_io.h"
#include "Emu/Cell/Modules/cellJpgDec.h"
#include "emucap_rpcs3_foreign_idm.h"
#include <cstdlib>
#include <iostream>
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid() { return 1; } }
namespace fmt { [[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz) { std::abort(); } }
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx { u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool) { std::abort(); } }
namespace f=emucap_rpcs3::foreign_idm;
namespace {
unsigned checks=0,provider_calls=0;
void check(bool value,const char* message) {
  ++checks; if(!value) { std::cerr<<"FAIL: "<<message<<'\n'; std::exit(1); }
}
uint64_t word(const f::Words& words,const std::string& name) {
  for(const auto& item:words) if(item.first==name) return item.second;
  std::cerr<<"missing word "<<name<<'\n'; std::abort();
}
template<class T> f::Entry entry(const id_manager::id_map<T>& map) {
  const auto* descriptor=g_fxo->emucap_idm_descriptor<id_manager::id_map<T>>();
  return {g_fxo->get_name<id_manager::id_map<T>>(),descriptor,descriptor->destroy,&map};
}
template<class T> void install() {
  for(bool dynamic:{false,true}) {
    const auto* descriptor=g_fxo->emucap_idm_descriptor<id_manager::id_map<T>>(dynamic);
    f::register_native<id_manager::id_map<T>>(g_fxo->get_name<id_manager::id_map<T>>(),descriptor,descriptor->destroy);
  }
}
void run() {
  install<lv2_io_buf>(); install<CellJpgDecSubHandle>();
  install<lv2_io_buf>(); // Repeated startup association is idempotent.
  f::register_provider(+[]()->std::array<f::Binding,2> {
    ++provider_calls;
    using Map=id_manager::id_map<lv2_io_buf>;
    const auto* normal=g_fxo->emucap_idm_descriptor<Map>(false);
    const auto* dynamic=g_fxo->emucap_idm_descriptor<Map>(true);
    const auto name=g_fxo->get_name<Map>();
    return {f::binding<Map>(name,normal,normal->destroy),f::binding<Map>(name,dynamic,dynamic->destroy)};
  });
  check(provider_calls==0,"startup registration defers all descriptor reads");
  const std::string prefix="idm.foreign.id_manager::id_map<lv2_io_buf>.";
  id_manager::id_map<lv2_io_buf> a,b;
  a.highest_index=b.highest_index=2;
  a.vec_keys[1]=b.vec_keys[1]=id_manager::id_key(0x44000001,~0u);
  auto ae=entry(a),be=entry(b);
  f::Words original,moved,changed; std::string error;
  check(f::capture_entries({&ae,1},original,error)&&error.empty(),"typed actual native empty map capture");
  check(provider_calls>0,"descriptor providers run only at observation after startup");
  check(f::capture_entries({&be,1},moved,error)&&moved==original,"native relocation independent");
  check(word(original,"idm.foreign.family_count")==31,"all31 foreign families have presence records");
  check(word(original,prefix+"present")==1&&word(original,prefix+"highest_index")==2,"presence and cursor");
  check(word(original,prefix+"capacity")==lv2_io_buf::id_count,"actual native capacity");
  check(word(original,prefix+"slot.1.value")==0x44000001&&word(original,prefix+"slot.1.type")==~0u,"freed generation/key retained");
  check(word(original,prefix+"slot.1.present")==0&&word(original,prefix+"slot.1.private_present")==0,"both native reference stores observed");
  check(word(original,"idm.foreign.id_manager::id_map<HeapInfo>.present")==0,"absent differs from initialized empty");
  b.highest_index=3;
  check(f::capture_entries({&be,1},changed,error)&&changed!=original,"allocation cursor divergence");
  b.highest_index=2;b.vec_keys[1]=id_manager::id_key(0x44010001,~0u);
  check(f::capture_entries({&be,1},changed,error)&&changed!=original,"freed key generation divergence");
  b.vec_keys[1]=a.vec_keys[1];b.vec_keys.back()=id_manager::id_key(0x44ffffff,~0u);
  check(f::capture_entries({&be,1},changed,error)&&changed!=original,"key beyond highest_index retained");
  b.vec_keys.back()=id_manager::id_key();
  const auto before=a.vec_keys;const auto cursor=a.highest_index;
  check(f::capture_entries({&ae,1},changed,error)&&changed==original,"repeat const capture");
  bool unchanged=a.highest_index==cursor;
  for(size_t i=0;i<a.vec_keys.size();++i) unchanged&=a.vec_keys[i].value()==before[i].value()&&a.vec_keys[i].type()==before[i].type()&&!a.vec_data[i].observe()&&!a.private_copy[i];
  check(unchanged,"capture leaves every key/cursor/reference untouched");
  auto reject=[&](f::Entry candidate,const char* message) {
    f::Words result={{"sentinel",17}};error.clear();
    check(!f::capture_entries({&candidate,1},result,error)&&!error.empty(),message);
    check(result==f::Words{{"sentinel",17}},"failure does not publish partial witness");
  };
  auto invalid=ae;invalid.name="id_manager::id_map<not_in_pinned_inventory>";reject(invalid,"unknown family rejected even empty");
  invalid=ae;invalid.descriptor=&b;reject(invalid,"wrong native descriptor rejected before cast");
  invalid=ae;invalid.destroy=nullptr;reject(invalid,"wrong native destructor identity rejected");
  invalid=ae;invalid.object=nullptr;reject(invalid,"null initialized object rejected");
  a.highest_index=a.vec_keys.size()+1;reject(ae,"cursor exceeding capacity rejected");a.highest_index=cursor;
  a.vec_keys[1]=id_manager::id_key(0x44000001,0x44000000);reject(ae,"reserved/live key without instance rejected");a.vec_keys[1]=before[1];
  auto object=stx::make_shared<lv2_io_buf>(1,2,3,4);
  a.vec_data[1]=object;reject(ae,"nonempty foreign object fails domain");
  check(object->block_count==1&&object->block_size==2&&a.vec_data[1].observe()==object.get(),"failure leaves live native object/reference untouched");
  a.vec_data[1].reset();a.private_copy[1]=object;
  reject(ae,"retained private_copy fails even with no live vec_data");
  check(a.private_copy[1].get()==object.get(),"retained native reference unchanged");a.private_copy[1].reset();
  f::Entry duplicates[]={ae,ae};changed={{"sentinel",17}};
  check(!f::capture_entries(duplicates,changed,error)&&changed==f::Words{{"sentinel",17}},"duplicate initialized family rejected atomically");
  id_manager::id_map<HeapInfo> heap;
  id_manager::id_map<CellJpgDecSubHandle> jpg;
  f::Entry entries[]={entry(heap),entry(jpg),ae};
  check(f::capture_entries(entries,changed,error),"actual hidden HeapInfo and public map types");
  auto ordered=changed;std::reverse(std::begin(entries),std::end(entries));
  check(f::capture_entries(entries,changed,error)&&changed==ordered,"FXO creation/iteration order independent");
  for(const auto name: {"id_manager::id_map<lv2_obj>","id_manager::id_map<named_thread<ppu_thread>>","id_manager::id_map<named_thread<spu_thread>>","id_manager::id_map<lv2_memory_container>","id_manager::id_map<ppu_thread>"}) {
    f::Entry core{name,nullptr,nullptr,nullptr};
    check(f::capture_entries({&core,1},changed,error),"known5 are skipped without dereference or duplicated capture");
  }
  f::Entry ordinary{"ordinary_non_idm_fxo",nullptr,nullptr,nullptr};
  check(f::capture_entries({&ordinary,1},changed,error),"other FXO domains remain outside this helper");
  // An exact known name alone never establishes reader provenance.
  id_manager::id_map<lv2_io_buf> unregistered;
  auto unknown_reader=entry(unregistered);unknown_reader.name="id_manager::id_map<score_ctx>";
  reject(unknown_reader,"missing exact typed family reader rejected");

  // Exercise the ACTUAL iterator/descriptor relationship, not just supplied
  // entries. Native init() uses normal records; init<T>() uses dyn_type<T,T>.
  g_fixed_typemap.init();
  bool normal=true;size_t initialized=0;
  for(const auto& item:*g_fxo) {
    ++initialized;
    normal&=item.first.destroy!=nullptr;
    if(item.first.name==ae.name)
      normal&=std::addressof(item.first)==g_fxo->emucap_idm_descriptor<id_manager::id_map<lv2_io_buf>>(false);
  }
  check(normal&&initialized==3,"real bulk native initialization uses registered normal descriptor");
  check(f::capture(changed,error),"real initialized fixed_typemap capture");
  check(word(changed,prefix+"present")==1&&word(changed,prefix+"highest_index")==0,"bulk capture observes original native metadata");
  const auto bulk=changed;
  check(f::capture(changed,error)&&bulk==changed,"real iterator capture observational and repeatable");
  check(g_fxo->is_init<id_manager::id_map<HeapInfo>>()&&g_fxo->get<id_manager::id_map<HeapInfo>>().highest_index==0,"observer does not construct guest HeapInfo instances");
  g_fixed_typemap.clear();
  g_fixed_typemap.reset();
  check(g_fixed_typemap.init<id_manager::id_map<lv2_io_buf>>()!=nullptr,"actual explicit map initialization");
  const auto first=*g_fxo->begin();
  check(std::addressof(first.first)==g_fxo->emucap_idm_descriptor<id_manager::id_map<lv2_io_buf>>(true),"real explicit initialization uses registered dynamic descriptor");
  check(f::capture(changed,error)&&word(changed,prefix+"present")==1&&
        word(changed,"idm.foreign.id_manager::id_map<HeapInfo>.present")==0,"capture handles explicit descriptor and absent maps");
  g_fixed_typemap.clear();
  check(f::capture(changed,error)&&word(changed,prefix+"present")==0,"uninitialized native FXO is observed without creation");
  check(!g_fxo->is_init(),"observation leaves FXO uninitialized");

  // Conflict must fail closed, not silently replace an established reader.
  const auto* descriptor=g_fxo->emucap_idm_descriptor<id_manager::id_map<lv2_io_buf>>();
  f::register_projector(ae.name,descriptor,descriptor->destroy,
                       &f::Reader<id_manager::id_map<HeapInfo>>::capture);
  reject(ae,"ambiguous registered reader rejected before any wrong-type cast");
}
}
int main(int argc,char**) {
  if(argc>1) {for(const auto name:f::families()) std::cout<<name<<'\n';return 0;}
  run();std::cout<<"rpcs3_foreign_idm_native: "<<checks<<" checks PASS (actual native maps, hidden type, identity registry)\n";
}
