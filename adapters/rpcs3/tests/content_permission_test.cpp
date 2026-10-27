// SPDX-License-Identifier: GPL-2.0-or-later
// Included after exact native content_permission and PSF constructors/methods.
#include "emucap_rpcs3.h"
#include <cstdlib>
#include <iostream>
#include <map>
#include <source_location>
namespace c=emucap_rpcs3::content_permission;
using Native=::content_permission;
namespace {
unsigned checks=0,file_calls=0;bool observing=false;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool value,const char* why){++checks;if(!value){std::cerr<<"FAIL: "<<why<<'\n';std::abort();}}
void outside(){check(!observing,"no native notify/wait/file/diagnostic service inside capture");}
uint64_t word(const c::State& state,const std::string& key){for(const auto& [name,value]:state.words)if(name==key)return value;std::cerr<<"missing "<<key<<'\n';std::abort();}
std::string bytes(const c::State& state,const std::string& prefix){std::string result(word(state,prefix+".length"),'\0');for(std::size_t i=0;i<result.size();++i)result[i]=static_cast<char>(word(state,prefix+".byte."+std::to_string(i)));return result;}
c::View snapshot(){c::View view;std::string error;check(emucap_content_permission_read(view,error),"actual const native reader snapshot");return view;}
auto inventory(){std::vector<std::pair<std::string,const void*>> result;if(g_fxo->is_init())for(const auto& [type,pointer]:*g_fxo)result.emplace_back(type.name,pointer);return result;}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
namespace logs {registerer::registerer(channel&){} void message::broadcast(const char*,const fmt_type_info*,...)const{outside();}}
namespace utils {u64 _get_main_tid(){return 1;}}
namespace fmt {[[noreturn]]void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}}
template<> void fmt_class_string<std::string>::format(std::string&,u64){check(false,"unexpected native diagnostic formatting");}
template<> void fmt_class_string<fs::error>::format(std::string&,u64){check(false,"unexpected native File error formatting");}
namespace fs {
thread_local error g_tls_error=error::ok;
bool remove_all(const std::string&,bool,bool){++file_calls;check(false,"native remove_all trap: fixture must clear temp ONLY at teardown");return false;}
}
void atomic_wait_engine::notify_one(const void*){outside();}
void atomic_wait_engine::notify_all(const void*){outside();}
void atomic_wait_engine::wait(const void*,u32,u64,atomic_wait::info*){check(false,"native init_mutex never waits in capture or fixture");}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
void c::NativeAccess::test_entry(psf::entry& source,unsigned field,std::uint32_t value){
    if(field==0)source.m_type=static_cast<psf::format>(value);
    else if(field==1)source.m_max_size=value;
    else if(field==2)source.m_value_integer=value;
    else source.m_value_string=std::string("inactive\0last",13);
}
int main(int argc,char** argv){
    check(argc==5,"prepared real backing directories/digest supplied before capture");
    const std::string backing_a=argv[1],backing_b=argv[2],digest=argv[3];
    check(digest.size()==64,"complete prepared SHA256 directory-tree witness");
    c::PathProof original;original.logical_id=101;original.guest_path="/dev_hdd0/game/GAME00001";original.backing=c::Backing::materialized;original.entry_count=2;original.byte_count=std::stoull(argv[4]);
    for(std::size_t i=0;i<32;++i)original.tree_sha256[i]=static_cast<uint8_t>(std::stoul(digest.substr(i*2,2),nullptr,16));
    using Key=std::pair<c::PathRole,std::string>;
    std::map<Key,c::PathProof> registered;
    auto add=[&](c::PathRole role,const std::string& native,uint64_t id,const std::string& guest){auto proof=original;proof.role=role;proof.logical_id=id;proof.guest_path=guest;registered.emplace(Key{role,native},proof);};
    add(c::PathRole::directory,"GAME00001",101,"/dev_hdd0/game/GAME00001");
    add(c::PathRole::directory,"GAME00002",102,"/dev_hdd0/game/GAME00002");
    add(c::PathRole::temporary,backing_a,201,"/dev_hdd0/game/_GDATA_123");
    add(c::PathRole::temporary,backing_b,201,"/dev_hdd0/game/_GDATA_123");
    emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;const auto generation=pause.request_pause();
    c::FrozenBoundary boundary{generation,true,true,true,true};
    c::Work work=c::Work::idle;unsigned verifications=0,resolutions=0;
    c::VerifyDependencies dependencies=[&](uint64_t gen,std::string&){++verifications;return gen==boundary.generation?work:c::Work::unknown;};
    c::ResolveRegisteredPath resolver=[&](uint64_t gen,c::PathRole role,std::string_view native,c::PathProof& proof,std::string&){
        ++resolutions;if(gen!=boundary.generation)return false;const auto found=registered.find({role,std::string(native)});if(found==registered.end())return false;proof=found->second;return true;
    };
    c::State output;std::string error;
    auto capture=[&](const c::FrozenBoundary& b,const c::VerifyDependencies& deps,const c::ResolveRegisteredPath& paths){observing=true;const bool ok=c::capture(b,deps,paths,output,error);observing=false;return ok;};
    auto observe=[&]{return capture(boundary,dependencies,resolver);};
    check(pause.wait_until_quiescent(generation),"authentic coordinator generation frozen");
    check(!g_fxo->is_init(),"native FXO starts uninitialized");
    check(observe()&&!g_fxo->is_init()&&!resolutions,"uninitialized capture never constructs/resolves");
    check(output.words.size()==3&&!word(output,"content_permission.fxo_initialized"),"uninitialized has no fake native fields");
    const auto uninitialized=output;
    g_fxo->reset();const auto* sentinel=g_fxo->init<atomic_t<u32>>(0xabcdef01);
    check(observe()&&output!=uninitialized&&word(output,"content_permission.fxo_initialized")==1&&!word(output,"content_permission.present"),"initialized FXO absent target distinct");
    check(!g_fxo->is_init<Native>(),"absent capture leaves actual target absent");
    auto* native=g_fxo->init<Native>(); // Actual native default constructor.
    check(native&&native->dir.empty()&&native->temp.empty()&&native->sfo.empty()&&!native->can_create&&!native->exists,"actual default constructor fields");
    const auto initialized_inventory=inventory();const auto default_view=snapshot();
    check(observe()&&word(output,"content_permission.present")==1&&!word(output,"content_permission.init.initialized"),"present default/uninitialized mutex captures");
    check(snapshot()==default_view&&inventory()==initialized_inventory&&sentinel->load()==0xabcdef01,"default capture preserves all typed native fields/FXO");
    const auto defaults=output;
    {auto lock=native->init.init();check(bool(lock),"genuine native init lock acquired before capture");check(c::NativeAccess::mutex(native->init)==c::InitPhase::busy,"genuine init lock busy");check(!observe()&&output==defaults&&!error.empty(),"busy initialization rejects before string/PSF reads");}
    check(c::NativeAccess::mutex(native->init)==c::InitPhase::initialized,"genuine init lock destruction publishes initialized");
    check(observe()&&output!=defaults&&word(output,"content_permission.init.initialized")==1,"initialized mutex distinct from default");
    auto ready=output;
    {auto lock=native->init.access();check(bool(lock),"actual native access lock");check(!observe()&&output==ready,"active native access user rejected");{auto second=native->init.access();check(bool(second)&&!observe()&&output==ready,"two native access users rejected");}}
    check(observe()&&output==ready,"access teardown restores exact witness");
    {auto lock=native->init.reset();check(bool(lock),"actual native reset lock");check(!observe()&&output==ready,"active reset rejected");}
    check(observe()&&output==defaults,"actual reset teardown returns native uninitialized phase");
    {auto lock=native->init.init();lock.cancel();check(c::NativeAccess::mutex(native->init)==c::InitPhase::uninitialized,"native cancelled init remains uninitialized");}
    {auto lock=native->init.init();check(bool(lock),"native initialization prepared before populated state");}
    std::string array(517,'\0');for(std::size_t i=0;i<array.size();++i)array[i]=static_cast<char>(i%256);
    native->sfo.emplace("STRING",psf::string(4,std::string("A\0B-over-max-last",17)));
    native->sfo.emplace("INT",psf::entry(0x80000001u));native->sfo.emplace("ARRAY",psf::array(1024,array));
    native->sfo.emplace(std::string("ZZ\0KEY",6),psf::string(8,std::string("end\0x",5)));
    check(observe()&&word(output,"content_permission.sfo.count")==4,"all actual native registry entries");
    check(bytes(output,"content_permission.sfo.0.stored_bytes")==array&&word(output,"content_permission.sfo.1.integer")==0x80000001u,"full binary array + unsigned integer bits");
    check(bytes(output,"content_permission.sfo.2.stored_bytes")==native->sfo.at("STRING").as_string()&&word(output,"content_permission.sfo.2.max_size")==4,"stored bytes beyond native max retained without save/truncation");
    check(bytes(output,"content_permission.sfo.3.key")==std::string("ZZ\0KEY",6)&&bytes(output,"content_permission.sfo.3.stored_bytes")==std::string("end\0x",5),"all embedded NUL key/value bytes preserved");
    const auto psf_baseline=output;const auto registry=native->sfo;
    native->sfo.clear();for(auto it=registry.rbegin();it!=registry.rend();++it)native->sfo.emplace(it->first,it->second);
    check(observe()&&output==psf_baseline,"native map ordering independent of insertion order");
    for(unsigned field=0;field<4;++field){
        auto& entry=native->sfo.at(field==3?"INT":"STRING");const auto prior=entry;
        c::NativeAccess::test_entry(entry,field,field==0?static_cast<uint32_t>(psf::format::array):0x80000001u);
        check(observe()&&output!=psf_baseline,"each native PSF type/max/inactive integer/inactive string field joins projection");entry=prior;
    }
    auto& binary=native->sfo.at("ARRAY");auto changed=binary.as_string();changed.back()^=0x80;binary=changed;
    check(observe()&&output!=psf_baseline,"last binary array bit changes projection");binary=array;
    c::NativeAccess::test_entry(binary,0,0x1234);output=psf_baseline;
    check(!observe()&&output==psf_baseline&&!error.empty(),"unknown actual PSF enum fails atomically without native getters");binary=registry.at("ARRAY");
    for(uint32_t bits:{1u,0x80000000u,0xffffffffu}){native->can_create=bits;check(observe()&&word(output,"content_permission.can_create")==bits&&output!=psf_baseline,"every native can_create bit preserved");}native->can_create=0;
    native->exists=true;check(observe()&&word(output,"content_permission.exists")==1&&output!=psf_baseline,"exists native flag");native->exists=false;
    for(uint32_t mode=1;mode<=4;++mode){native->mode=static_cast<Native::check_mode>(mode);check(observe()&&word(output,"content_permission.mode")==mode&&output!=psf_baseline,"all actual native check modes");}
    native->mode=static_cast<Native::check_mode>(0xffffffffu);output=psf_baseline;check(!observe()&&output==psf_baseline,"unknown native mode fails atomic");native->mode=Native::check_mode::not_set;
    native->dir="GAME00001";native->temp=backing_a;
    check(observe()&&resolutions>=2,"nonempty native paths resolve only by exact registered role/input");
    check(bytes(output,"content_permission.dir.guest_path")=="/dev_hdd0/game/GAME00001"&&bytes(output,"content_permission.temp.guest_path")=="/dev_hdd0/game/_GDATA_123","registered guest paths preserved without host prefix");
    check(word(output,"content_permission.temp.byte_count")==original.byte_count&&word(output,"content_permission.temp.tree_sha256.byte.31")==original.tree_sha256[31],"entire prepared native backing digest/extent included");
    const auto full=output;const auto native_fields=snapshot();
    for(unsigned i=0;i<3;++i)check(observe()&&output==full&&snapshot()==native_fields&&inventory()==initialized_inventory&&!file_calls,"repeat capture nonmutation of actual fields/FXO/backing and no File API");
    native->temp=backing_b;check(observe()&&output==full,"actual relocated host backing alias stable through registered logical identity");native->temp=backing_a;
    native->dir="GAME00002";check(observe()&&output!=full,"registered logical target change changes projection");native->dir="GAME00001";output=full;
    auto reject=[&](const char* why){check(!observe()&&output==full&&!error.empty(),why);};
    native->temp=backing_a+"-unregistered";reject("unregistered temporary native backing is not guessed");native->temp=backing_a;
    native->dir="unregistered/GAME00001";reject("same basename does not fabricate logical dir");native->dir="GAME00001";
    check(!capture(boundary,dependencies,{})&&output==full,"missing resolver fails for nonempty native paths");
    for(unsigned fault=0;fault<6;++fault){
        c::ResolveRegisteredPath invalid=[&](uint64_t gen,c::PathRole role,std::string_view raw,c::PathProof& proof,std::string& e){if(!resolver(gen,role,raw,proof,e))return false;
            if(fault==0)proof={};else if(fault==1)proof.logical_id=0;else if(fault==2)proof.guest_path.clear();else if(fault==3)proof.role=c::PathRole::unknown;else if(fault==4)proof.backing=c::Backing::unknown;else proof.backing=c::Backing::known_absent;return true;};
        check(!capture(boundary,dependencies,invalid)&&output==full,"incomplete/unknown/contradictory registered path proof fails atomic");
    }
    auto& temp_proof=registered.at({c::PathRole::temporary,backing_a});temp_proof.tree_sha256.back()^=1;
    check(observe()&&output!=full,"last backing digest byte joins projection");temp_proof.tree_sha256.back()^=1;output=full;
    c::PathProof absent;absent.role=c::PathRole::temporary;absent.logical_id=202;absent.guest_path="/dev_hdd0/game/_GDATA_124";absent.backing=c::Backing::known_absent;
    const auto missing=backing_a+"-known-absent";registered.emplace(Key{c::PathRole::temporary,missing},absent);native->temp=missing;
    check(observe()&&output!=full&&word(output,"content_permission.temp.backing")==static_cast<uint32_t>(c::Backing::known_absent),"registered actual missing path differs from materialized backing without fake digest");native->temp=backing_a;output=full;
    for(auto status:{c::Work::unknown,c::Work::pending,c::Work::detached}){work=status;reject("unknown/pending/detached dependency work rejected");}work=c::Work::idle;
    check(!capture(boundary,{},resolver)&&output==full,"missing dependency verifier defaults closed");
    for(unsigned field=0;field<4;++field){auto b=boundary;if(field==0)b.all_writers_excluded=false;if(field==1)b.fxo_lifetimes=false;if(field==2)b.vfs_lifetimes=false;if(field==3)b.loader_ui_producer_lifetimes=false;
        check(!capture(b,dependencies,resolver)&&output==full,"every actual writer/FXO/VFS/loader/UI lifetime lease required");}
    auto b=boundary;b.generation=0;check(!capture(b,dependencies,resolver)&&output==full,"zero generation fails");b.generation=boundary.generation+1;check(!capture(b,dependencies,resolver)&&output==full,"wrong real generation fails");
    coordinator=nullptr;reject("missing actual coordinator rejects");coordinator=&pause;
    verifications=0;check(observe()&&output==full,"baseline before coordinator callback matrix");const auto verifier_count=verifications;
    for(unsigned point=1;point<=verifier_count;++point)for(unsigned mutation=0;mutation<3;++mutation){
        emucap_rpcs3::PauseCoordinator local,other;coordinator=&local;auto local_boundary=boundary;local_boundary.generation=local.request_pause();other.request_pause();unsigned calls=0;
        c::VerifyDependencies revoke=[&](uint64_t gen,std::string&){if(++calls==point){if(mutation==0)local.resume(gen);else if(mutation==1)coordinator=&other;else coordinator=nullptr;}return c::Work::idle;};
        check(!capture(local_boundary,revoke,resolver)&&output==full&&calls==point,"actual pointer/quiescence rechecked after EVERY dependency callback returning idle");coordinator=&pause;
    }
    for(unsigned point=1;point<=2;++point){
        emucap_rpcs3::PauseCoordinator local;coordinator=&local;auto lb=boundary;lb.generation=local.request_pause();unsigned calls=0;
        c::ResolveRegisteredPath revoke=[&](uint64_t gen,c::PathRole role,std::string_view raw,c::PathProof& proof,std::string& e){const bool result=resolver(gen,role,raw,proof,e);if(++calls==point)local.resume(gen);return result;};
        check(!capture(lb,dependencies,revoke)&&output==full&&calls==point,"resolver returning true after resume cannot publish");coordinator=&pause;
    }
    c::View view=snapshot();view.sfo.back().key=view.sfo.front().key;
    check(!c::project(view,boundary,dependencies,resolver,output,error)&&output==full,"duplicate/reordered PSF input rejected");
    view=snapshot();view.presence=c::Presence::absent;check(!c::project(view,boundary,dependencies,resolver,output,error)&&output==full,"absence with actual fields rejected");
    const auto second_key=Key{c::PathRole::directory,"GAME00002"};const auto second_proof=registered.at(second_key);
    registered.at(second_key)=registered.at({c::PathRole::directory,"GAME00001"});
    native->dir="GAME00001";check(observe(),"same-proof DIR fixture first native name captures");const auto literal_first=output;
    native->dir="GAME00002";
    check(observe()&&output!=literal_first,"different literal guest DIR must differ with IDENTICAL resolver proof");
    check(bytes(output,"content_permission.dir")=="GAME00002"&&word(output,"content_permission.dir.length")==9,"all literal native DIR bytes/length are independent of proof");
    {auto reset=native->init.reset();check(bool(reset),"prepare genuine dormant mutex for literal DIR regression");}
    native->dir="GAME00001";check(observe(),"dormant same-proof DIR fixture captures");const auto dormant_first=output;
    native->dir="GAME00002";check(observe()&&output!=dormant_first&&bytes(output,"content_permission.dir")=="GAME00002","dormant literal DIR remains distinct with identical proof");
    check(word(defaults,"content_permission.dir.length")==0,"present default/dormant empty DIR has explicit zero length");
    {auto init=native->init.init();check(bool(init),"restore actual native mutex initialized phase");}
    registered.at(second_key)=second_proof;native->dir="GAME00001";check(observe()&&output==full,"restore same native permission state after DIR regressions");
    pause.resume(generation);reject("resumed coordinator cannot capture");
    native->temp.clear(); // ONLY fixture teardown: never native destructor with temp.
    g_fxo->clear();check(!g_fxo->is_init()&&!file_calls,"actual native destructor after explicit safe temp teardown never invokes File API");
    std::cout<<"rpcs3-content-permission: "<<checks<<" checks PASS; actual default ctor/PSF/init_mutex + FXO/gen, no file service\n";
}
