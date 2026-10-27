// SPDX-License-Identifier: GPL-2.0-or-later
#if defined(EMUCAP_RPCS3_PRIVATE_INPUT)
#include "stdafx.h"
#endif
#include "native_input_profile.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace emucap_rpcs3::native_input_profile
{
namespace
{
BirthSeal& seal() {static auto* value=new BirthSeal;return *value;}
[[noreturn]] void unsupported(const char* locus)
{
    seal().revoke();
    std::fprintf(stderr,"[emucap-private-input] unsupported before effect: %s\n",locus);
    std::fflush(stderr);std::abort();
}
}
bool requested()
{
    static const bool value=[] {
        const char* env=std::getenv("EMUCAP_RPCS3_PRIVATE_INPUT");
        if(!env) return false;
        if(std::strcmp(env,"digital-v1")!=0) unsupported("unknown private input profile");
        return true;
    }();
    return value;
}
void reject_external_v1(const char* locus) {if(requested()) unsupported(locus);}
pad_state::Data neutral_birth_data_v1()
{
    pad_state::Data result;
    for(std::size_t offset=4;offset<8;++offset) result.button[offset]=128;
    result.button[20]=512;result.button[21]=399;result.button[22]=512;result.button[23]=512;
    return result;
}
bool BirthSeal::establish(const std::string& configuration,std::string& error)
{
    std::lock_guard lock(mutex_);
    if(established_ || poisoned_ || configuration.empty())
    {poisoned_=true;error="private input birth seal missing/duplicate";return false;}
    configuration_=configuration;established_=true;error.clear();return true;
}
bool BirthSeal::claim(const void* owner,const std::string& configuration,std::string& error)
{
    std::lock_guard lock(mutex_);
    if(!established_ || poisoned_ || !owner || owner_ || configuration!=configuration_)
    {poisoned_=true;error="private input creator identity/configuration mismatch";return false;}
    owner_=owner;error.clear();return true;
}
bool BirthSeal::valid(const void* owner,const std::string& configuration,std::string& error)
{
    std::lock_guard lock(mutex_);
    if(!established_ || poisoned_ || !owner || owner!=owner_ || configuration!=configuration_)
    {poisoned_=true;error="private input birth provenance revoked";return false;}
    error.clear();return true;
}
bool BirthSeal::owns(const void* owner,std::string& error)
{
    std::lock_guard lock(mutex_);
    if(!established_ || poisoned_ || !owner || owner!=owner_)
    {poisoned_=true;error="private input bound object missing/retired";return false;}
    error.clear();return true;
}
bool BirthSeal::retire(const void* owner,std::string& error)
{
    std::lock_guard lock(mutex_);
    const bool match=established_ && !poisoned_ && owner && owner==owner_;
    poisoned_=true;
    if(!match) {error="private input foreign/duplicate retirement";return false;}
    error.clear();return true;
}
void BirthSeal::revoke() {std::lock_guard lock(mutex_);poisoned_=true;}
}

#if defined(EMUCAP_RPCS3_PRIVATE_INPUT)
#include "Input/pad_thread.h"
#include "Emu/System.h"
#include "Emu/Cell/PPUModule.h"
#include "Emu/Cell/Modules/cellPad.h"
#include "Emu/system_config.h"
#include "Utilities/Thread.h"
#include <bit>

namespace emucap_rpcs3::native_input_profile
{
namespace
{
thread_local bool creator=false;
std::string actual_configuration()
{
    // Keep exact bytes, including input mapping/history settings. The private
    // backend never loads, defaults or clears this config during capture.
    return "private-digital-v1\n"+g_cfg_input.to_string()+"\n"+g_cfg.io.to_string();
}
void require_resolved_profile()
{
    if(Emu.DeserialManager() || g_cfg.io.keyboard.get()!=keyboard_handler::null ||
       g_cfg.io.mouse.get()!=mouse_handler::null || g_cfg.io.move.get()!=move_handler::null ||
       bool(g_cfg.io.mouse_based_gyro_enabled)) unsupported("resolved config/restore");
    for(const auto* player:g_cfg_input.player)
        if(player->handler.get()!=pad_handler::null) unsupported("input config external handler");
}
template<class S,class D> void copy_data(const S& source,D& destination)
{
    static_assert(std::size(source.button)==64);
    destination.len=source.len;
    for(std::size_t i=0;i<64;++i) destination.button[i]=source.button[i];
}
template<class S,class D> void copy_float_bits(const S& source,D& destination)
{
    static_assert(sizeof(source[0])==4);
    for(std::size_t i=0;i<destination.size();++i) destination[i]=std::bit_cast<std::uint32_t>(source[i]);
}
}
CreatorV1::CreatorV1()
{
    if(!requested()) return;
    if(creator || pad::g_pad_thread.load() || pad::g_started.load()) unsupported("creator already born");
    require_resolved_profile();std::string error;
    if(!seal().establish(actual_configuration(),error)) unsupported(error.c_str());
    creator=true;active_=true;
}
CreatorV1::~CreatorV1() {if(active_) creator=false;}
void claim_birth_v1(pad_thread* object,void* qt_thread,void* window)
{
    if(!requested()) return;
    if(!creator || qt_thread || window) unsupported("foreign Pad creator/Qt lifetime");
    std::string error;
    if(!seal().claim(object,actual_configuration(),error)) unsupported(error.c_str());
}
void retire_v1(pad_thread* object)
{
    if(!requested()) return;
    std::string error;
    // FXO destruction may outlive Native configuration statics. No config
    // reader or service call is permitted in this retirement path.
    if(!seal().retire(object,error)) unsupported(error.c_str());
}
std::shared_ptr<Pad> make_pad_v1(std::uint32_t port)
{
    static_assert(CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X==4 && CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y==5 &&
        CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X==6 && CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y==7);
    static_assert(CELL_PAD_BTN_OFFSET_SENSOR_X==20 && CELL_PAD_BTN_OFFSET_SENSOR_Y==21 &&
        CELL_PAD_BTN_OFFSET_SENSOR_Z==22 && CELL_PAD_BTN_OFFSET_SENSOR_G==23);
    static_assert(DEFAULT_MOTION_X==512 && DEFAULT_MOTION_Y==399 && DEFAULT_MOTION_Z==512 && DEFAULT_MOTION_G==512);
    if(port>=7) unsupported("private Pad port");
    auto result=std::make_shared<Pad>(pad_handler::null,port,
        port==0 ? CELL_PAD_STATUS_CONNECTED|CELL_PAD_STATUS_ASSIGN_CHANGES : CELL_PAD_STATUS_DISCONNECTED,
        CELL_PAD_CAPABILITY_PS3_CONFORMITY|CELL_PAD_CAPABILITY_HP_ANALOG_STICK,CELL_PAD_DEV_TYPE_STANDARD);
    // Construct actual neutral backing before publication/g_started. Native
    // Pad's ctor leaves data words and external offsets zero; no poller or
    // future Guest ClearBuf may be relied upon to establish this first sample.
    const auto neutral=neutral_birth_data_v1();
    for(std::size_t word=0;word<neutral.button.size();++word) result->data.button[word]=neutral.button[word];
    for(std::size_t axis=0;axis<4;++axis)
    {
        result->m_sticks[axis].m_offset=static_cast<u32>(4+axis);
        result->m_sticks_external[axis].m_offset=static_cast<u32>(4+axis);
        result->m_sensors[axis].m_offset=static_cast<u32>(20+axis);
        result->m_sensors[axis].m_value=neutral.button[20+axis];
    }
    return result;
}
void Reader::initialize(pad_thread& object)
{
    std::lock_guard lock(pad::g_pad_mutex);
    std::string error;
    // Main-thread creator already sealed/checked config before publication.
    // Do not race GUI config writers from this worker. Current-config proof at
    // observation remains a separate, unavailable retained-lease dependency.
    if(!seal().owns(&object,error)) unsupported(error.c_str());
    if(!object.m_handlers.empty() || object.m_curthread || object.m_curwindow)
        unsupported("private Pad initialized after external backend");
    for(const auto& pad:object.m_pads) if(pad) unsupported("private Pad initialized twice");
    for(std::size_t i=0;i<object.m_pads.size();++i)
    {
        // Null is only the Native enum identity. No NullPadHandler is built or
        // relied upon to connect: the actual Native Pad gets connected at birth.
        object.m_pads[i]=make_pad_v1(static_cast<std::uint32_t>(i));
        object.m_pads_connected[i]=i==0;
    }
    object.m_info.now_connect=1;
}
bool run_private_v1(pad_thread& object)
{
    if(!requested()) return false;
    Reader::initialize(object);
    pad::g_started=true;
    // Return to named_thread::entry_point2, which publishes its real finished
    // state. FXO still owns the Context/backing until actual named_thread
    // destruction. In particular, never call state(): it drains opaque tasks.
    // This is not a pending-task/continuation receipt; admission stays false.
    return true;
}

#define COPY(name) destination.name=source.name
void Reader::copy(const Pad& source,pad_state::Pad& destination)
{
    destination.present=true;
    destination.m_pad_handler=static_cast<std::uint32_t>(source.m_pad_handler);
    COPY(m_player_id);COPY(m_buffer_cleared);COPY(m_port_status);COPY(m_device_capability);
    COPY(m_device_type);COPY(m_class_type);COPY(m_class_profile);COPY(m_vendor_id);COPY(m_product_id);
    COPY(m_disconnection_timer);COPY(m_pressure_intensity_button_index);COPY(m_pressure_intensity_button_pressed);
    COPY(m_pressure_intensity_toggled);COPY(m_pressure_intensity);COPY(m_adjust_pressure_last);
    COPY(m_analog_limiter_button_index);COPY(m_analog_limiter_button_pressed);COPY(m_analog_limiter_toggled);
    COPY(m_analog_limiter_enabled_last);COPY(m_orientation_reset_button_index);COPY(m_last_rumble_time_us);
    COPY(m_cable_state);COPY(m_battery_level);COPY(ldd);COPY(is_fake_pad);
    destination.copilot_count=source.copilots.size();
    copy_data(source.data,destination.data);copy_data(source.ldd_data,destination.ldd_data);
    destination.m_buttons.clear();destination.m_buttons.reserve(source.m_buttons.size());
    for(const auto& input:source.m_buttons)
    {
        pad_state::Button output;
        output.m_offset=input.m_offset;output.m_outKeyCode=input.m_outKeyCode;output.m_value=input.m_value;
        output.m_pressed=input.m_pressed;output.m_key_combos=input.m_key_combos;output.m_actual_value=input.m_actual_value;
        output.m_analog=input.m_analog;output.m_trigger=input.m_trigger;output.m_pressed_keys=input.m_pressed_keys;
        destination.m_buttons.push_back(std::move(output));
    }
    for(std::size_t i=0;i<4;++i)
    {
        const auto& input=source.m_sticks[i];auto& output=destination.m_sticks[i];
        output.m_offset=input.m_offset;output.m_value=input.m_value;
        output.m_key_combos_min=input.m_key_combos_min;output.m_key_combos_max=input.m_key_combos_max;
        output.m_pressed_keys_min=input.m_pressed_keys_min;output.m_pressed_keys_max=input.m_pressed_keys_max;
        output.m_pressed_combos_min=input.m_pressed_combos_min;output.m_pressed_combos_max=input.m_pressed_combos_max;
        output.m_stick_min=input.m_stick_min;output.m_stick_max=input.m_stick_max;output.m_stick_val=input.m_stick_val;
        const auto& sensor=source.m_sensors[i];auto& copy=destination.m_sensors[i];
        copy.m_offset=sensor.m_offset;copy.m_keyCode=sensor.m_keyCode;
        // b8 owns a byte; reject invalid storage instead of collapsing it.
        const auto mirrored=std::bit_cast<std::uint8_t>(sensor.m_mirrored);
        if(mirrored>1) unsupported("noncanonical b8 sensor storage");
        copy.m_mirrored=mirrored!=0;
        copy.m_shift=sensor.m_shift;copy.m_value=sensor.m_value;
        destination.m_sticks_external[i]={source.m_sticks_external[i].m_offset,source.m_sticks_external[i].m_value};
    }
    for(std::size_t i=0;i<2;++i)
        destination.m_vibrate_motors[i]={source.m_vibrate_motors[i].is_large_motor,
            source.m_vibrate_motors[i].value,source.m_vibrate_motors[i].adjusted_value};
    destination.m_buttons_external.clear();destination.m_buttons_external.reserve(source.m_buttons_external.size());
    for(const auto& input:source.m_buttons_external)
        destination.m_buttons_external.push_back({input.m_offset,input.m_outKeyCode,input.m_value,input.m_pressed});
    const auto& move=source.move_data;auto& copy=destination.move_data;
#define MOVE(name) copy.name=move.name
    MOVE(external_device_id);MOVE(external_device_read);MOVE(external_device_write);MOVE(external_device_data);
    MOVE(external_device_connected);MOVE(external_device_read_requested);MOVE(external_device_write_requested);
    MOVE(calibration_requested);MOVE(calibration_succeeded);MOVE(magnetometer_enabled);MOVE(orientation_enabled);
    MOVE(last_velocity_update_time_us);MOVE(temperature);
#undef MOVE
#define FLOAT(name) copy_float_bits(move.name,copy.name)
    FLOAT(quaternion);FLOAT(accelerometer);FLOAT(gyro);FLOAT(prev_gyro);FLOAT(angular_acceleration);
    FLOAT(magnetometer);FLOAT(prev_pos_world);FLOAT(vel_world);FLOAT(prev_vel_world);FLOAT(accel_world);
    FLOAT(angvel_world);FLOAT(angaccel_world);
#undef FLOAT
}
void Reader::copy(const mouse_gyro_handler& source,pad_state::Gyro& destination)
{
    destination.enabled=source.m_enabled.load();destination.active=source.m_active.load();
    destination.reset=source.m_reset.load();destination.x=source.m_gyro_x.load();
    destination.y=source.m_gyro_y.load();destination.z=source.m_gyro_z.load();
}
void Reader::copy(const pad_thread& source,pad_state::Thread& destination)
{
    destination.present=true;destination.qt_thread_present=source.m_curthread!=nullptr;
    destination.window_present=source.m_curwindow!=nullptr;destination.handlers_count=source.m_handlers.size();
    destination.info={source.m_info.now_connect,source.m_info.system_info,source.m_info.ignore_input};
    for(std::size_t i=0;i<7;++i)
    {destination.pads[i]={};if(source.m_pads[i]) copy(*source.m_pads[i],destination.pads[i]);}
    destination.connected=source.m_pads_connected;COPY(num_ldd_pad);COPY(m_mask_start_press_to_resume);
    COPY(m_track_start_press_begin_timestamp);COPY(m_resume_emulation_flag);COPY(m_ps_button_pressed);
    destination.m_home_menu_open=source.m_home_menu_open.load();copy(source.m_mouse_gyro,destination.gyro);
}
#undef COPY
void Reader::copy(const pad_info& source,pad_state::Metadata& destination)
{
    destination.present=true;destination.max_connect=source.max_connect.load();
    for(std::size_t i=0;i<7;++i)
    {
        destination.port_setting[i]=source.port_setting[i];
        const auto& input=source.reported_info[i];auto& output=destination.reported_info[i];
        output={input.vendor_id,input.product_id,input.port_status,input.device_capability,
            input.device_type,input.pclass_type,input.pclass_profile};
    }
}
void Reader::copy_globals(pad_state::View& destination)
{
    destination.enabled=pad::g_enabled.load();destination.reset=pad::g_reset.load();
    destination.started=pad::g_started.load();destination.home_menu_requested=pad::g_home_menu_requested.load();
    destination.title=pad::g_title_id;
}
}
#endif
