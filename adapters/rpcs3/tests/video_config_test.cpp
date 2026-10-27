// Actual SDK native types and exact avconf constructor body included by runner.
#include "emucap_rpcs3_pause.h"
#include <bit>
#include <cstdlib>
#include <iostream>
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid(){return 1;} }
namespace fmt { [[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();} }
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
// Descriptor linkage guards: neither serializer entry may run in this test.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-noreturn"
namespace rsx {avconf::avconf(utils::serial&){std::abort();} void avconf::save(utils::serial&){std::abort();}}
#pragma clang diagnostic pop
namespace v=emucap_rpcs3::video_config;
namespace {
unsigned checks=0;
void check(bool valid,const char* why){++checks;if(!valid){std::cerr<<"FAIL: "<<why<<'\n';std::exit(1);}}
uint64_t word(const v::Words& words,const char* key){for(const auto& [k,n]:words)if(k==key)return n;std::cerr<<"missing "<<key<<'\n';std::exit(1);}
auto inventory(){std::vector<std::pair<std::string,const void*>> r;if(g_fxo->is_init())for(const auto& entry:*g_fxo)r.emplace_back(entry.first.name,entry.second);return r;}
}
int main(){
    emucap_rpcs3::PauseCoordinator pause;auto gen=pause.request_pause();
    bool rsx_ack=true,lifetimes=true,all_writers=true; // Explicit fixture lease controls; no native renderer constructed.
    v::Frozen frozen=[&](uint64_t g){return pause.is_quiescent(g)&&rsx_ack&&lifetimes&&all_writers;};
    v::Words out;std::string error;
    check(pause.wait_until_quiescent(gen),"actual coordinator generation acknowledged");
    check(v::capture(frozen,gen,out,error)&&!g_fxo->is_init(),"uninitialized actual FXO capture does not construct");
    check(out.size()==5&&word(out,"video.avconf.fxo_initialized")==0&&word(out,"video.resc.present")==0,"two independent uninitialized presences without fake field witnesses");
    auto uninitialized=out;
    g_fxo->reset();const auto* sentinel=g_fxo->init<atomic_t<u32>>(0x10304050u);
    const auto absent_inventory=inventory();
    check(v::capture(frozen,gen,out,error),"actual FXO initialized with both video families absent");
    check(out!=uninitialized&&out.size()==5&&word(out,"video.avconf.fxo_initialized")==1&&word(out,"video.resc.fxo_initialized")==1,"absent differs from FXO uninitialized");
    check(inventory()==absent_inventory&&!g_fxo->is_init<rsx::avconf>()&&!g_fxo->is_init<cell_resc_manager>(),"absence capture neither creates nor reorders native objects");
    auto* resc=g_fxo->init<cell_resc_manager>();
    check(resc&&!resc->is_initialized.load(),"actual native RESC SDK defaults initialized before observation");
    check(v::capture(frozen,gen,out,error)&&word(out,"video.avconf.present")==0&&word(out,"video.resc.present")==1,"FXO family presence independent of config initialization");
    check(word(out,"video.resc.config.flip_mode")==0,"FINAL RESC config field included even when inactive");
    auto* av=g_fxo->init<rsx::avconf>();
    check(av&&av->aspect==CELL_VIDEO_OUT_ASPECT_16_9&&av->resolution_x==1280,"actual SDK avconf with native ctor body and typed config input");
    check(v::capture(frozen,gen,out,error),"both exact native FXO config objects captured");
    check(out.size()==24&&word(out,"video.avconf.scan_mode")==1,"all ten AV plus nine RESC fields included");
    const auto original=out;const auto original_inventory=inventory();
    check(word(out,"video.avconf.gamma_bits")==0x3f800000u,"native atomic gamma bits preserved");
    for(uint32_t bits:{0u,0x80000000u,0x7fa12345u,0x7fc12345u,0x7fc54321u,0xffffffffu}){
        av->gamma=std::bit_cast<float>(bits);
        check(v::capture(frozen,gen,out,error),"all gamma bit patterns captured without numeric filtering");
        check(word(out,"video.avconf.gamma_bits")==bits,"gamma payload/sign bits exact");
        check(std::bit_cast<uint32_t>(av->gamma.load())==bits&&inventory()==original_inventory,"capture never normalizes gamma or changes native FXO fields/order");
    }
    av->gamma=1.f;
    const std::pair<const char*,std::function<void()>> av_changes[]={
      {"stereo",[&]{av->stereo_enabled=true;}},{"format",[&]{av->format=255;}},
      {"aspect",[&]{av->aspect=255;}},{"resolution_id",[&]{av->resolution_id=255;}},
      {"pitch",[&]{av->scanline_pitch=0x80000000u;}},{"width",[&]{av->resolution_x=0xffffffffu;}},
      {"height",[&]{av->resolution_y=0xffffffffu;}},{"state",[&]{av->state=0xffffffffu;}},
      {"scan_mode",[&]{av->scan_mode=255;}}};
    auto reset_av=[&]{av->stereo_enabled=false;av->format=0;av->aspect=CELL_VIDEO_OUT_ASPECT_16_9;av->resolution_id=2;av->scanline_pitch=0;av->gamma=1.f;av->resolution_x=1280;av->resolution_y=720;av->state=0;av->scan_mode=1;};
    for(const auto& [name,change]:av_changes){(void)name;reset_av();change();check(v::capture(frozen,gen,out,error)&&out!=original,"each native AV field perturbation changes projection");}
    reset_av();
    uint32_t* resc_fields[]={&resc->buffer_mode,&resc->config.size,&resc->config.resource_policy,&resc->config.support_modes,
      &resc->config.ratio_mode,&resc->config.pal_temporal_mode,&resc->config.interlace_mode,&resc->config.flip_mode};
    for(auto* field:resc_fields){*field=0x80000001u;check(v::capture(frozen,gen,out,error)&&out!=original,"each native RESC config word changes projection even inactive");*field=0;}
    resc->config.flip_mode=0x12345678u;
    check(v::capture(frozen,gen,out,error)&&word(out,"video.resc.config.flip_mode")==0x12345678u,"FINAL RESC last field exact value");
    resc->config.flip_mode=0;resc->is_initialized=true;
    check(v::capture(frozen,gen,out,error)&&out!=original&&word(out,"video.resc.is_initialized")==1,"active config captures status without timing/GPU assumptions");
    resc->is_initialized=false;check(v::capture(frozen,gen,out,error)&&out==original,"reset values repeat stably");
    rsx::avconf a,b;v::Words one,two;
    check(&a!=&b&&v::project_avconf(true,&a,one,error)&&v::project_avconf(true,&b,two,error)&&one==two,"actual native object relocation does not affect canonical config");
    auto malformed=one;check(!v::project_avconf(false,&a,one,error)&&one==malformed,"contradictory FXO phase fails atomically");
    cell_resc_manager c,d;
    check(v::project_resc(true,&c,one,error)&&v::project_resc(true,&d,two,error)&&one==two,"native RESC relocation stable");
    malformed=one;check(!v::project_resc(false,&c,one,error)&&one==malformed,"RESC contradictory presence fails atomically");
    // Different creation order cannot change domain order (AV first, RESC second).
    g_fxo->clear();g_fxo->reset();av=g_fxo->init<rsx::avconf>();resc=g_fxo->init<cell_resc_manager>();
    check(v::capture(frozen,gen,out,error)&&out==original,"native FXO allocation order does not change canonical family order");
    check(out[1].first=="video.avconf.fxo_initialized"&&out[13].first=="video.resc.fxo_initialized","canonical field/family sequence explicit");
    check(!v::capture(frozen,0,out,error)&&out==original,"zero generation rejected atomically");
    check(!v::capture(frozen,gen+1,out,error)&&out==original,"wrong real coordinator generation rejected atomically");
    check(!v::capture({},gen,out,error)&&out==original,"missing actual frozen lease rejected atomically");
    for(bool* proof:{&rsx_ack,&lifetimes,&all_writers}){*proof=false;check(!v::capture(frozen,gen,out,error)&&out==original,"missing RSX ack/writer/lifetime exclusion rejected atomically");*proof=true;}
    unsigned calls=0;v::Frozen revoke=[&](uint64_t g){if(++calls==3)pause.resume(g);return frozen(g);};
    check(!v::capture(revoke,gen,out,error)&&out==original&&calls==3,"lease revoked between family reads leaves no partial output");
    check(!v::capture(frozen,gen,out,error)&&out==original,"resumed actual generation rejected");
    gen=pause.request_pause();pause.cancel();check(!v::capture(frozen,gen,out,error)&&out==original,"cancelled native freeze rejected");
    (void)sentinel;g_fxo->clear();check(!g_fxo->is_init(),"native fixture teardown");
    std::cout<<"rpcs3-video-config: "<<checks<<" checks PASS; 19 fields/two actual native FXOs; no GPU/clock/service/save\n";
}
