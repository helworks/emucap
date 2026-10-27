// Pure typed projection only; no Native writer/profile/admission claim.
// SPDX-License-Identifier: GPL-2.0-or-later
#if __has_include("emucap_rpcs3_pad_state.h")
#include "emucap_rpcs3_pad_state.h"
#include <iostream>
#include <stdexcept>
namespace p = emucap_rpcs3::pad_state;
namespace {
unsigned checks = 0;
void check(bool ok, const char* why) { ++checks; if(!ok) throw std::runtime_error(why); }
p::View sample() {
  p::View v;
  v.metadata.present = true; v.metadata.max_connect = 9; // Preserve raw, never clamp.
  v.thread.present = true; v.thread.info.now_connect = 1;
  v.title = std::string("a\0b",3); v.enabled = true; v.started = true;
  for(unsigned i=0;i<7;++i) {
    auto& pad=v.thread.pads[i];pad.present=true;pad.m_player_id=i;
    pad.m_port_status=i==0?1:0;v.thread.connected[i]=i==0;
  }
  return v;
}
p::Projection project(const p::View& v) {
  p::Projection out;std::string error;
  check(p::project(v,out,error),error.c_str());return out;
}
template<class Mutate> void distinguish(Mutate mutate) {
  auto a=sample(),b=a;mutate(b);
  check(project(a)!=project(b),"typed field/history bytes were omitted or normalized");
}
void fields() {
#define PAD_FIELD(name) distinguish([](auto& v){++v.thread.pads[6].name;})
  PAD_FIELD(m_pad_handler); PAD_FIELD(m_player_id); PAD_FIELD(m_port_status);
  PAD_FIELD(m_device_capability); PAD_FIELD(m_device_type); PAD_FIELD(m_class_type);
  PAD_FIELD(m_class_profile); PAD_FIELD(m_vendor_id); PAD_FIELD(m_product_id);
  PAD_FIELD(m_disconnection_timer); PAD_FIELD(m_pressure_intensity_button_index);
  PAD_FIELD(m_pressure_intensity); PAD_FIELD(m_analog_limiter_button_index);
  PAD_FIELD(m_orientation_reset_button_index); PAD_FIELD(m_last_rumble_time_us);
  PAD_FIELD(m_cable_state); PAD_FIELD(m_battery_level);
#undef PAD_FIELD
#define PAD_BOOL(name) distinguish([](auto& v){v.thread.pads[6].name=!v.thread.pads[6].name;})
  PAD_BOOL(m_buffer_cleared); PAD_BOOL(m_pressure_intensity_button_pressed);
  PAD_BOOL(m_pressure_intensity_toggled); PAD_BOOL(m_adjust_pressure_last);
  PAD_BOOL(m_analog_limiter_button_pressed); PAD_BOOL(m_analog_limiter_toggled);
  PAD_BOOL(m_analog_limiter_enabled_last); PAD_BOOL(ldd); PAD_BOOL(is_fake_pad);
#undef PAD_BOOL
  distinguish([](auto& v){v.thread.pads[6].data.len=-2147483647-1;});
  distinguish([](auto& v){v.thread.pads[6].data.button[63]=0xffff;});
  distinguish([](auto& v){v.thread.pads[6].ldd_data.button[63]=0x8123;});
  distinguish([](auto& v){v.thread.pads[6].ldd_data.len=-1;});
  distinguish([](auto& v){v.metadata.port_setting[6]=0x80000001u;});
  distinguish([](auto& v){v.metadata.max_connect=7;});
#define REPORTED(name) distinguish([](auto& v){++v.metadata.reported_info[6].name;})
  REPORTED(vendor_id); REPORTED(product_id); REPORTED(port_status); REPORTED(device_capability);
  REPORTED(device_type); REPORTED(pclass_type); REPORTED(pclass_profile);
#undef REPORTED
  distinguish([](auto& v){v.thread.pads[6].m_buttons.emplace_back();});
  distinguish([](auto& v){p::Button b;b.m_key_combos={{{1,7}},{{3,0xffffffffu}}};b.m_pressed_keys[9]=65535;v.thread.pads[6].m_buttons.push_back(b);});
  distinguish([](auto& v){v.thread.pads[6].m_sticks[3].m_pressed_combos_max[0xffffffffu]=0xffff;});
  distinguish([](auto& v){v.thread.pads[6].m_sticks[3].m_stick_val=0;});
  distinguish([](auto& v){v.thread.pads[6].m_sensors[3].m_shift=-32768;});
  distinguish([](auto& v){v.thread.pads[6].m_vibrate_motors[1].adjusted_value=255;});
  distinguish([](auto& v){v.thread.pads[6].m_buttons_external.push_back({1,2,3,true});});
  distinguish([](auto& v){v.thread.pads[6].m_sticks_external[3].m_value=65535;});
  distinguish([](auto& v){v.thread.pads[6].move_data.external_device_read[37]=0xff;});
  distinguish([](auto& v){v.thread.pads[6].move_data.external_device_write[39]=0xff;});
  distinguish([](auto& v){v.thread.pads[6].move_data.external_device_data[4]=0xff;});
  distinguish([](auto& v){v.thread.pads[6].move_data.quaternion[3]=0x80000000u;});
  distinguish([](auto& v){v.thread.pads[6].move_data.angaccel_world[2]=0x7fc01234u;});
  auto nan1=sample(),nan2=sample();nan1.thread.pads[0].move_data.gyro[0]=0x7fc01234u;
  nan2.thread.pads[0].move_data.gyro[0]=0x7fc01235u;
  check(project(nan1)!=project(nan2),"NaN payload collapsed");
  distinguish([](auto& v){v.thread.pads[6].move_data.temperature=-32768;});
  distinguish([](auto& v){v.thread.info.ignore_input=true;});
  distinguish([](auto& v){v.thread.info.system_info=0x80000000u;});
  distinguish([](auto& v){v.thread.num_ldd_pad=1;});
  distinguish([](auto& v){v.thread.connected[6]=true;});
  distinguish([](auto& v){v.thread.m_mask_start_press_to_resume=3;});
  distinguish([](auto& v){v.thread.m_track_start_press_begin_timestamp=0xffffffffffffffffull;});
  distinguish([](auto& v){v.thread.m_resume_emulation_flag=true;});
  distinguish([](auto& v){v.thread.m_ps_button_pressed=true;});
  distinguish([](auto& v){v.thread.m_home_menu_open=true;});
  distinguish([](auto& v){v.thread.gyro.x=-123;});
  distinguish([](auto& v){v.thread.gyro.active=true;});
  distinguish([](auto& v){v.home_menu_requested=true;});
  distinguish([](auto& v){v.reset=true;});
  distinguish([](auto& v){v.title[1]='x';});
}
void reject_atomically() {
  p::Projection out;out.words={{"sentinel",7}};const auto keep=out;std::string error;
  auto bad=sample();bad.thread.pads[0].copilot_count=1;
  check(!p::project(bad,out,error)&&out==keep,"copilot graph was silently dropped");
  bad=sample();bad.thread.handlers_count=1;
  check(!p::project(bad,out,error)&&out==keep,"opaque handler state was admitted");
  bad=sample();bad.thread.qt_thread_present=true;
  check(!p::project(bad,out,error)&&out==keep,"Qt lifetime alias was admitted");
  bad=sample();bad.thread.pads[6].present=false;
  check(!p::project(bad,out,error)&&out==keep,"missing Native backing was replaced by fake zeros");
  unsigned calls=0;
  check(!p::capture(1,[&](auto,std::string&){++calls;return true;},out,error)&&out==keep,
        "phase1 enabled admission with an unresolved sys_io ledger");
  check(calls==0&&error.find("sys_io")!=std::string::npos,"phase1 guard delegated its missing proof");
}
}
int main(){try{fields();reject_atomically();std::cout<<checks<<" private Pad projection checks PASS; admission remains unsupported\n";}
catch(const std::exception& e){std::cerr<<"projection FAILED: "<<e.what()<<'\n';return 1;}}
#else
#include <iostream>
int main(){std::cerr<<"missing typed private Pad projection API\n";return 1;}
#endif
