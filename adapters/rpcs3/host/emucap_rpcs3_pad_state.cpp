// SPDX-License-Identifier: GPL-2.0-or-later
#include "emucap_rpcs3_pad_state.h"

#include <stdexcept>
#include <type_traits>

namespace emucap_rpcs3::pad_state
{
namespace
{
// Limits reject complete oversized copies; they never truncate a witness.
constexpr std::size_t max_collection = 4096, max_words = 262144;
struct Encoder
{
    Projection result;
    template<class T> void put(const std::string& key, T value)
    {
        if (result.words.size() >= max_words) throw std::length_error("Pad projection word bound");
        std::uint64_t bits;
        if constexpr (std::is_same_v<T,bool>) bits = value ? 1 : 0;
        else bits = static_cast<std::make_unsigned_t<T>>(value);
        result.words.emplace_back(key,bits);
    }
    template<class C> void sequence(const std::string& key, const C& values)
    {
        if (values.size() > max_collection) throw std::length_error("Pad collection bound: " + key);
        put(key+".length",values.size());
        std::size_t i=0;
        for (const auto& value:values) encode(key+"["+std::to_string(i++)+"]",value);
    }
    template<class T> void encode(const std::string& k, const T& v) requires std::is_integral_v<T> { put(k,v); }
    template<class T,std::size_t N> void encode(const std::string& k,const std::array<T,N>& v) { sequence(k,v); }
    template<class T> void encode(const std::string& k,const std::vector<T>& v) { sequence(k,v); }
    void encode(const std::string& k,const std::set<std::uint32_t>& v) { sequence(k,v); }
    void encode(const std::string& k,const std::map<std::uint32_t,std::uint16_t>& v)
    {
        if(v.size()>max_collection) throw std::length_error("Pad map bound: "+k);
        put(k+".length",v.size()); std::size_t i=0;
        for(const auto& [key,value]:v) {const auto p=k+"["+std::to_string(i++)+"]";put(p+".key",key);put(p+".value",value);}
    }
#define FIELD(name) encode(k+"." #name,v.name)
    void encode(const std::string& k,const Data& v) {FIELD(len);FIELD(button);}
    void encode(const std::string& k,const Button& v)
    {FIELD(m_offset);FIELD(m_outKeyCode);FIELD(m_value);FIELD(m_pressed);FIELD(m_key_combos);
     FIELD(m_actual_value);FIELD(m_analog);FIELD(m_trigger);FIELD(m_pressed_keys);}
    void encode(const std::string& k,const ButtonExternal& v)
    {FIELD(m_offset);FIELD(m_outKeyCode);FIELD(m_value);FIELD(m_pressed);}
    void encode(const std::string& k,const AnalogStick& v)
    {FIELD(m_offset);FIELD(m_value);FIELD(m_key_combos_min);FIELD(m_key_combos_max);
     FIELD(m_pressed_keys_min);FIELD(m_pressed_keys_max);FIELD(m_pressed_combos_min);FIELD(m_pressed_combos_max);
     FIELD(m_stick_min);FIELD(m_stick_max);FIELD(m_stick_val);}
    void encode(const std::string& k,const AnalogStickExternal& v) {FIELD(m_offset);FIELD(m_value);}
    void encode(const std::string& k,const AnalogSensor& v)
    {FIELD(m_offset);FIELD(m_keyCode);FIELD(m_mirrored);FIELD(m_shift);FIELD(m_value);}
    void encode(const std::string& k,const VibrateMotor& v) {FIELD(is_large_motor);FIELD(value);FIELD(adjusted_value);}
    void encode(const std::string& k,const Move& v)
    {FIELD(external_device_id);FIELD(external_device_read);FIELD(external_device_write);FIELD(external_device_data);
     FIELD(external_device_connected);FIELD(external_device_read_requested);FIELD(external_device_write_requested);
     FIELD(calibration_requested);FIELD(calibration_succeeded);FIELD(magnetometer_enabled);FIELD(orientation_enabled);
     FIELD(last_velocity_update_time_us);FIELD(quaternion);FIELD(accelerometer);FIELD(gyro);FIELD(prev_gyro);
     FIELD(angular_acceleration);FIELD(magnetometer);FIELD(prev_pos_world);FIELD(vel_world);FIELD(prev_vel_world);
     FIELD(accel_world);FIELD(angvel_world);FIELD(angaccel_world);FIELD(temperature);}
    void encode(const std::string& k,const Pad& v)
    {FIELD(present);FIELD(m_pad_handler);FIELD(m_player_id);FIELD(m_buffer_cleared);
     FIELD(m_port_status);FIELD(m_device_capability);FIELD(m_device_type);FIELD(m_class_type);FIELD(m_class_profile);
     FIELD(m_vendor_id);FIELD(m_product_id);FIELD(m_disconnection_timer);FIELD(m_pressure_intensity_button_index);
     FIELD(m_pressure_intensity_button_pressed);FIELD(m_pressure_intensity_toggled);FIELD(m_pressure_intensity);
     FIELD(m_adjust_pressure_last);FIELD(m_analog_limiter_button_index);FIELD(m_analog_limiter_button_pressed);
     FIELD(m_analog_limiter_toggled);FIELD(m_analog_limiter_enabled_last);FIELD(m_orientation_reset_button_index);
     FIELD(m_last_rumble_time_us);FIELD(m_cable_state);FIELD(m_battery_level);FIELD(m_buttons);FIELD(m_sticks);
     FIELD(m_sensors);FIELD(m_vibrate_motors);FIELD(m_buttons_external);FIELD(m_sticks_external);FIELD(copilot_count);
     FIELD(data);FIELD(ldd);FIELD(ldd_data);FIELD(is_fake_pad);FIELD(move_data);}
    void encode(const std::string& k,const Reported& v)
    {FIELD(vendor_id);FIELD(product_id);FIELD(port_status);FIELD(device_capability);FIELD(device_type);
     FIELD(pclass_type);FIELD(pclass_profile);}
    void encode(const std::string& k,const Metadata& v)
    {FIELD(present);FIELD(max_connect);FIELD(port_setting);FIELD(reported_info);}
    void encode(const std::string& k,const Info& v) {FIELD(now_connect);FIELD(system_info);FIELD(ignore_input);}
    void encode(const std::string& k,const Gyro& v) {FIELD(enabled);FIELD(active);FIELD(reset);FIELD(x);FIELD(y);FIELD(z);}
    void encode(const std::string& k,const Thread& v)
    {FIELD(present);FIELD(qt_thread_present);FIELD(window_present);FIELD(handlers_count);FIELD(info);FIELD(pads);
     FIELD(connected);FIELD(num_ldd_pad);FIELD(m_mask_start_press_to_resume);FIELD(m_track_start_press_begin_timestamp);
     FIELD(m_resume_emulation_flag);FIELD(m_ps_button_pressed);FIELD(m_home_menu_open);FIELD(gyro);}
#undef FIELD
};
}
bool project(const View& view,Projection& out,std::string& error)
{
    if(!view.thread.present || view.thread.qt_thread_present || view.thread.window_present || view.thread.handlers_count)
    {error="private Pad thread/backends/lifetimes unsupported";return false;}
    for(const auto& pad:view.thread.pads)
        if(!pad.present || pad.copilot_count) {error="private Pad backing/copilot graph unsupported";return false;}
    try
    {
        Encoder encoder;
        encoder.put("pad_state.schema",std::uint32_t{1});
        encoder.encode("metadata",view.metadata); encoder.encode("thread",view.thread);
        encoder.put("enabled",view.enabled); encoder.put("reset",view.reset); encoder.put("started",view.started);
        encoder.put("home_menu_requested",view.home_menu_requested);
        if(view.title.size()>max_collection) throw std::length_error("Pad title bound");
        encoder.put("title.length",view.title.size());
        for(std::size_t i=0;i<view.title.size();++i)
            encoder.put("title["+std::to_string(i)+"]",static_cast<std::uint8_t>(view.title[i]));
        out=std::move(encoder.result); error.clear(); return true;
    }
    catch(const std::exception& exception) {error=exception.what();return false;}
}
bool capture(std::uint64_t,const VerifyDependencies&,Projection&,std::string& error)
{
    error="private input admission unavailable: sys_io dequeued continuation/Guest10000us ledger and MCP retained transaction unresolved";
    return false;
}
}
