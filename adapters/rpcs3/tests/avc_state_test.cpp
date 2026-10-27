// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_avc_state.h"
#include "emucap_rpcs3.h"
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <iostream>
#ifdef EMUCAP_AVC_NATIVE_TEST
#include <shared_mutex>
#include <unistd.h>
#endif
namespace a=emucap_rpcs3::avc_state;
namespace {
unsigned checks=0;
emucap_rpcs3::PauseCoordinator* coordinator=nullptr;
void check(bool ok,const char* why){++checks;if(!ok){std::cerr<<"FAIL ["<<checks<<"] "<<why<<'\n';std::exit(1);}}
std::uint64_t value(const a::State& state,const std::string& key) {
  const auto it=std::find_if(state.words.begin(),state.words.end(),[&](const auto& v){return v.first==key;});
  check(it!=state.words.end(),"required canonical field exists");return it->second;
}
}
emucap_rpcs3::PauseCoordinator* emucap_rpcs3_pause_coordinator(){return coordinator;}
#ifndef EMUCAP_AVC_NATIVE_TEST
int main() {
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto gen=pause.request_pause();check(pause.wait_until_quiescent(gen),"actual frozen generation");
  const a::FrozenBoundary b{gen,true,true};
  unsigned proofs=0;
  a::VerifyDependencies verify=[&](std::uint64_t g,std::string&){++proofs;return g==gen&&pause.is_quiescent(g);};
  a::View view;a::State absent,baseline,out;std::string error="stale";
  check(a::project(view,b,verify,absent,error)&&error.empty()&&proofs==1,"absence requires independent dependencies");
  view.avc.present=view.avc2.present=view.cross.present=true;
  view.avc2.voice_muting_players={1,0x8000,0xffff};
  check(a::project(view,b,verify,baseline,error)&&baseline!=absent,"three presences and all players retained");
  check(a::project(view,b,verify,out,error)&&out==baseline,"repeat projection stable");
  auto changed=[&](const char* why,auto mutate){auto copy=view;mutate(copy);check(a::project(copy,b,verify,out,error)&&out!=baseline,why);};
  changed("AVC guest callback all bits",[](auto& v){v.avc.callback=0xfedcba98;});
  changed("AVC guest argument all bits",[](auto& v){v.avc.argument=0x80000001;});
  changed("AVC request counter all bits",[](auto& v){v.avc.request_counter=0xffffffff;});
  changed("AVC2 guest callback all bits",[](auto& v){v.avc2.callback=0xfedcba98;});
  changed("AVC2 guest argument all bits",[](auto& v){v.avc2.argument=0x80000001;});
  changed("full streaming mode",[](auto& v){v.avc2.streaming_mode=0x80000000;});
  changed("full mic sharing byte",[](auto& v){v.avc2.mic_out_stream_sharing=0xff;});
  changed("full video sharing byte",[](auto& v){v.avc2.video_stream_sharing=0x80;});
  changed("full video bitrate",[](auto& v){v.avc2.total_video_bitrate=0xffffffff;});
  changed("last u16 player retained",[](auto& v){v.avc2.voice_muting_players.back()=0xfffe;});
  changed("player count retained",[](auto& v){v.avc2.voice_muting_players.pop_back();});
  changed("voice muting retained",[](auto& v){v.avc2.voice_muting=true;});
  changed("video muting retained",[](auto& v){v.avc2.video_muting=true;});
  changed("speaker muting retained",[](auto& v){v.avc2.speaker_muting=true;});
  changed("negative zero bit pattern retained",[](auto& v){v.avc2.speaker_volume_bits=0x80000000;});
  auto nan=view;nan.avc2.speaker_volume_bits=0x7fc01234;
  check(a::project(nan,b,verify,out,error)&&value(out,"avc2.speaker_volume_bits")==0x7fc01234,"NaN payload retained without arithmetic");
  const auto nan_state=out;nan.avc2.speaker_volume_bits^=1;
  check(a::project(nan,b,verify,out,error)&&out!=nan_state,"one NaN payload bit changes witness");
  changed("full signed CrossController status",[](auto& v){v.cross.status=INT32_MIN;});
  changed("CrossController guest callback",[](auto& v){v.cross.callback=0xffffffff;});
  changed("CrossController guest argument",[](auto& v){v.cross.argument=0x80000001;});
  auto maximum=view;maximum.avc2.voice_muting_players.clear();
  for(std::uint32_t i=0;i<65536;++i)maximum.avc2.voice_muting_players.push_back(static_cast<std::uint16_t>(i));
  check(a::project(maximum,b,verify,out,error)&&value(out,"avc2.players.count")==65536&&value(out,"avc2.player.65535")==65535,"entire u16 keyspace retained without 64-player truncation");
  auto reject=[&](const a::View& v,const a::FrozenBoundary& frozen,const a::VerifyDependencies& proof,const char* why) {
    out=baseline;error.clear();check(!a::project(v,frozen,proof,out,error)&&out==baseline&&!error.empty(),why);
  };
  for(auto status:{INT32_MIN,-1,0,1,2,INT32_MAX}) {
    auto bad=view;bad.cross.status=status;bad.cross.thread_nonnull=true;
    reject(bad,b,verify,"nonnull connection worker rejects for every status, without join or inspection");
  }
  auto bad=view;std::swap(bad.avc2.voice_muting_players[0],bad.avc2.voice_muting_players[1]);reject(bad,b,verify,"unordered player view rejected atomically");
  bad=view;bad.avc2.voice_muting_players.push_back(0xffff);reject(bad,b,verify,"duplicate player rejected atomically");
  bad=view;bad.avc2.voice_muting_players.assign(65537,0);reject(bad,b,verify,"excess native set bound rejected");
  bad=view;bad.avc.present=false;bad.avc.callback=1;reject(bad,b,verify,"absent AVC cannot hide callback");
  bad=view;bad.avc2.present=false;reject(bad,b,verify,"absent AVC2 cannot hide players");
  bad=view;bad.cross.present=false;bad.cross.status=1;reject(bad,b,verify,"absent CrossController cannot hide status");
  for(unsigned family=0;family<3;++family) {
    auto copy=view;
    if(family==0)copy.avc={};if(family==1)copy.avc2={};if(family==2)copy.cross={};
    check(a::project(copy,b,verify,out,error)&&out!=baseline,"each native absence differs from presence");
  }
  reject(view,b,{},"missing external UI/producer proof rejects initialized fields");
  a::View empty;reject(empty,b,{},"missing proof also rejects absence");
  a::VerifyDependencies unknown=[](std::uint64_t,std::string&){return false;};reject(view,b,unknown,"unknown dependency evidence rejects");
  auto invalid=b;invalid.all_writers_excluded=false;reject(view,invalid,verify,"complete native writer exclusion required");
  invalid=b;invalid.fxo_hle_ui_callback_lifetimes_pinned=false;reject(view,invalid,verify,"FXO HLE UI callback teardown lifetimes must remain pinned");
  invalid=b;invalid.generation=0;reject(view,invalid,verify,"zero generation rejected");
  invalid=b;invalid.generation=gen+1;reject(view,invalid,verify,"stale actual generation rejected");
  coordinator=nullptr;reject(view,b,verify,"unmanaged capture rejected");coordinator=&pause;
  a::VerifyDependencies revoke=[&](std::uint64_t g,std::string&){pause.resume(g);return true;};
  reject(view,b,revoke,"dependency callback cannot resume the actual generation and publish");
  reject(view,b,verify,"resumed capture rejects atomically");
  std::cout<<"rpcs3_avc_state: "<<checks<<" projection checks PASS\n";
}
#else
namespace logs {registerer::registerer(channel&) {}}
namespace utils {u64 _get_main_tid(){return static_cast<u64>(getpid());}}
namespace fmt {
[[noreturn]] void raw_verify_error(std::source_location,const char8_t*,usz){std::abort();}
[[noreturn]] void raw_range_error(std::source_location,usz,usz){std::abort();}
}
void atomic_wait_engine::notify_one(const void*){check(false,"unexpected native OS notification");}
void atomic_wait_engine::notify_all(const void*){check(false,"unexpected native worker notification");}
void atomic_wait_engine::wait(const void*,u32,u64,atomic_wait::info*){check(false,"native worker wait forbidden");}
thread_local std::string_view g_tls_serialize_name;
stx::manual_typemap<void,0x20'00000,128> g_fixed_typemap;
namespace stx {u16 serial_breathe_and_tag(utils::serial&,std::string_view,bool){std::abort();}}
namespace stx {atomic_t<u32> g_launch_retainer{0};}
s32 get_cellSysutil_serialization_version(){check(false,"native serializer version must never be queried");return 0;}
void using_cellSysutil_serialization(){check(false,"native serializer must never be used");}
bool thread_base::join(bool) const {check(false,"native thread join forbidden");return false;}
thread_base::~thread_base() noexcept {check(false,"native thread destruction forbidden");}
// The full native inline declaration emits an otherwise unused static
// trampoline bootstrap. Do not allocate native executable code in this fixture.
thread_base::native_entry thread_base::make_trampoline(u64(*)(thread_base*)){return nullptr;}
void thread_base::initialize(void(*)()){check(false,"native worker entry forbidden");}
u64 thread_base::finalize(thread_state) noexcept {check(false,"native worker finalization forbidden");return 0;}
ppu_function_manager::ppu_function_manager(utils::serial&){check(false,"native PPU restore constructor forbidden");}
void ppu_function_manager::save(utils::serial&){check(false,"native PPU serializer forbidden");}
int main() {
  g_fxo->reset();
  emucap_rpcs3::PauseCoordinator pause;coordinator=&pause;
  const auto gen=pause.request_pause();check(pause.wait_until_quiescent(gen),"actual frozen native generation");
  const a::FrozenBoundary b{gen,true,true};
  bool external_idle=true;unsigned proof_calls=0;
  a::VerifyDependencies verify=[&](std::uint64_t g,std::string&){++proof_calls;return external_idle&&g==gen&&pause.is_quiescent(g);};
  a::State absent,baseline,out;std::string error;
  check(a::capture(b,verify,absent,error),"actual native absence capture with Sysutil guards");
  check(!g_fxo->is_init<avc_settings>()&&!g_fxo->is_init<avc2_settings>()&&!g_fxo->is_init<cross_controller>()&&!g_fxo->is_init<sysutil_cb_manager>(),"capture never constructs any native FXO");
  check(g_fxo->init<avc_settings>()&&g_fxo->init<avc2_settings>()&&g_fxo->init<cross_controller>()&&g_fxo->init<sysutil_cb_manager>(),"fixture explicitly initializes default native types without services");
  auto& avc=g_fxo->get<avc_settings>();auto& avc2=g_fxo->get<avc2_settings>();
  auto& cross=g_fxo->get<cross_controller>();auto& callbacks=g_fxo->get<sysutil_cb_manager>();
  check(a::capture(b,verify,baseline,error)&&baseline!=absent,"native initial fields and independent presences captured");
  auto read=[&](a::View& v){return a::NativeAccess::avc(avc,b,v,error)&&a::NativeAccess::avc2(avc2,b,v,error)&&a::NativeAccess::cross(cross,b,v,error);};
  a::View native_before;check(read(native_before),"all exact native const field getters execute");
  auto mutation=[&](const char* why,auto mutate,auto restore){mutate();check(a::capture(b,verify,out,error)&&out!=baseline,why);restore();};
  mutation("native AVC callback bits",[&]{avc.avc_cb=vm::cast(0xfedcba98);},[&]{avc.avc_cb=vm::null;});
  mutation("native AVC argument bits",[&]{avc.avc_cb_arg=vm::cast(0x80000001);},[&]{avc.avc_cb_arg=vm::null;});
  mutation("native AVC full atomic counter",[&]{avc.req_id_cnt=0xffffffff;},[&]{avc.req_id_cnt=0;});
  mutation("native AVC2 callback bits",[&]{avc2.avc2_cb=vm::cast(0xfedcba98);},[&]{avc2.avc2_cb=vm::null;});
  mutation("native AVC2 argument bits",[&]{avc2.avc2_cb_arg=vm::cast(0x80000001);},[&]{avc2.avc2_cb_arg=vm::null;});
  const auto mode=avc2.streaming_mode;
  mutation("native full streaming mode",[&]{avc2.streaming_mode=0x80000000;},[&]{avc2.streaming_mode=mode;});
  mutation("native full mic sharing byte",[&]{avc2.mic_out_stream_sharing=0xff;},[&]{avc2.mic_out_stream_sharing=0;});
  mutation("native full video sharing byte",[&]{avc2.video_stream_sharing=0x80;},[&]{avc2.video_stream_sharing=0;});
  mutation("native full video bitrate",[&]{avc2.total_video_bitrate=0xffffffff;},[&]{avc2.total_video_bitrate=0;});
  mutation("native full player set tail",[&]{avc2.voice_muting_players={1,0x8000,0xffff};},[&]{avc2.voice_muting_players.clear();});
  avc2.voice_muting_players={1,0x8000,0xfffe};check(a::capture(b,verify,out,error),"native ordered player set captured");
  const auto players=out;avc2.voice_muting_players.erase(0xfffe);avc2.voice_muting_players.insert(0xffff);
  check(a::capture(b,verify,out,error)&&out!=players&&value(out,"avc2.player.2")==0xffff,"last native player cannot be omitted");avc2.voice_muting_players.clear();
  mutation("native voice muting",[&]{avc2.voice_muting=false;},[&]{avc2.voice_muting=true;});
  mutation("native video muting",[&]{avc2.video_muting=false;},[&]{avc2.video_muting=true;});
  mutation("native speaker muting",[&]{avc2.speaker_muting=false;},[&]{avc2.speaker_muting=true;});
  const auto original_volume=std::bit_cast<std::uint32_t>(avc2.speaker_volume_level);
  avc2.speaker_volume_level=std::bit_cast<f32>(0u);check(a::capture(b,verify,out,error),"native positive zero captured");
  const auto positive_zero=out;avc2.speaker_volume_level=std::bit_cast<f32>(0x80000000u);
  check(a::capture(b,verify,out,error)&&out!=positive_zero&&value(out,"avc2.speaker_volume_bits")==0x80000000u,"native negative zero preserved exactly");
  avc2.speaker_volume_level=std::bit_cast<f32>(0x7fc01234u);check(a::capture(b,verify,out,error),"native NaN captured");
  const auto nan=out;avc2.speaker_volume_level=std::bit_cast<f32>(0x7fc01235u);
  check(a::capture(b,verify,out,error)&&out!=nan&&value(out,"avc2.speaker_volume_bits")==0x7fc01235u,"native NaN payload tail bit preserved");
  avc2.speaker_volume_level=std::bit_cast<f32>(original_volume);
  mutation("native CrossController signed status",[&]{cross.status=INT32_MIN;},[&]{cross.status=0;});
  mutation("native CrossController guest callback",[&]{cross.callback=vm::cast(0xffffffff);},[&]{cross.callback=vm::null;});
  mutation("native CrossController guest userdata",[&]{cross.userdata=vm::cast(0x80000001);},[&]{cross.userdata=vm::null;});
  a::View native_after;check(read(native_after)&&native_after==native_before,"field readers leave every native field unchanged");
  check(a::capture(b,verify,out,error)&&out==baseline,"mutations restored to exact native baseline");
  out=baseline;
  for(auto* mutex:{&avc.mutex_cb,&avc2.mutex_cb}) {
    check(mutex->try_lock(),"hold genuine native callback writer mutex");
    check(!a::capture(b,verify,out,error)&&out==baseline,"genuine native writer contention rejects atomically");mutex->unlock();
    check(mutex->try_lock_shared(),"hold genuine existing native reader");
    check(a::capture(b,verify,out,error)&&out==baseline,"genuine shared readers coexist");mutex->unlock_shared();
  }
  // Non-owning test token only: no named_thread object exists or is started.
  // Releasing before assertion/destruction makes any accidental service visible
  // through the trap support functions, rather than invoking a real worker.
  using Worker=typename decltype(cross.connection_thread)::element_type;
  alignas(Worker) std::byte token[sizeof(Worker)]{};
  cross.connection_thread.reset(reinterpret_cast<Worker*>(token));
  a::View unchanged=native_before;
  const bool getter_ok=a::NativeAccess::cross(cross,b,unchanged,error);
  const bool capture_ok=a::capture(b,verify,out,error);
  cross.connection_thread.release();
  check(!getter_ok&&unchanged==native_before&&!capture_ok&&out==baseline,"nonnull native pointer slot rejects without touching worker or publishing fields");
  unsigned invoked=0;
  callbacks.registered.push<false>(sysutil_cb_manager::dispatcher_cb{[&](ppu_thread&)->s32{++invoked;return 0;},{}});
  check(!a::capture(b,verify,out,error)&&out==baseline&&callbacks.registered&&invoked==0,"actual queued opaque callback rejects without consumption");
  {
    emucap_rpcs3::sysutil::DispatchCall frame;
    auto detached=callbacks.registered.pop_all();
    check(!callbacks.registered&&detached&&emucap_rpcs3::sysutil::active_dispatches()==1,"actual native FIFO detached under real first-statement frame guard");
    check(!a::capture(b,verify,out,error)&&out==baseline&&invoked==0,"actual popped-local FIFO frame blocks capture after published queue becomes empty");
  }
  callbacks.registered_callbacks_abort_handles.emplace_back();
  callbacks.registered_callbacks_abort_handles.back().push<false>(std::make_shared<atomic_t<bool>>(false));
  check(!a::capture(b,verify,out,error)&&out==baseline&&callbacks.registered_callbacks_abort_handles.back(),"retained actual abort handles reject even when inactive");
  callbacks.registered_callbacks_abort_handles.clear();
  external_idle=false;check(!a::capture(b,verify,out,error)&&out==baseline,"independent external UI/callback lifetime proof mandatory");external_idle=true;
  check(!a::capture(b,{},out,error)&&out==baseline,"unknown external dependency verifier rejects native capture");
  check(!a::capture({gen,false,true},verify,out,error)&&out==baseline,"native capture requires full writer exclusion");
  check(!a::capture({gen,true,false},verify,out,error)&&out==baseline,"native capture requires complete lifetime lease");
  check(!a::capture({gen+1,true,true},verify,out,error)&&out==baseline,"native capture requires actual current generation");
  unsigned injected=0;
  a::VerifyDependencies hostile=[&](std::uint64_t,std::string&) {
    if(++injected==2)callbacks.registered.push<false>(sysutil_cb_manager::dispatcher_cb{[&](ppu_thread&)->s32{++invoked;return 0;},{}});
    return true;
  };
  check(!a::capture(b,hostile,out,error)&&out==baseline&&callbacks.registered&&invoked==0,"final actual Sysutil guard catches a hostile dependency callback publishing work");
  {auto fixture_cleanup=callbacks.registered.pop_all();check(static_cast<bool>(fixture_cleanup),"fixture removes injected test closure without executing it");}
  check(a::capture(b,verify,out,error)&&out==baseline&&invoked==0,"native idle baseline recovers without service");
  a::VerifyDependencies revoke=[&](std::uint64_t g,std::string&){pause.resume(g);return true;};
  check(!a::capture(b,revoke,out,error)&&out==baseline,"native capture rejects proof callback revoking actual generation");
  check(proof_calls>0,"native capture actually used external proof callbacks");
  g_fxo->clear();
  std::cout<<"rpcs3_avc_state native: "<<checks<<" checks PASS; no worker/callback/serializer executed\n";
}
#endif
