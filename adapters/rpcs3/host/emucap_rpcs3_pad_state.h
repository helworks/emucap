// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace emucap_rpcs3::pad_state
{
// Owned typed copy, never a pointer/lifetime witness or an admission receipt.
struct Data { std::int32_t len{}; std::array<std::uint16_t,64> button{}; };
struct Button
{
    std::uint32_t m_offset{}, m_outKeyCode{};
    std::uint16_t m_value{};
    bool m_pressed{};
    std::vector<std::set<std::uint32_t>> m_key_combos;
    std::uint16_t m_actual_value{};
    bool m_analog{}, m_trigger{};
    std::map<std::uint32_t,std::uint16_t> m_pressed_keys;
};
struct ButtonExternal
{
    std::uint32_t m_offset{}, m_outKeyCode{};
    std::uint16_t m_value{};
    bool m_pressed{};
};
struct AnalogStick
{
    std::uint32_t m_offset{};
    std::uint16_t m_value{128};
    std::vector<std::set<std::uint32_t>> m_key_combos_min, m_key_combos_max;
    std::map<std::uint32_t,std::uint16_t> m_pressed_keys_min, m_pressed_keys_max,
        m_pressed_combos_min, m_pressed_combos_max;
    std::uint8_t m_stick_min{}, m_stick_max{128}, m_stick_val{128};
};
struct AnalogStickExternal { std::uint32_t m_offset{}; std::uint16_t m_value{128}; };
struct AnalogSensor
{
    std::uint32_t m_offset{}, m_keyCode{};
    bool m_mirrored{};
    std::int16_t m_shift{};
    std::uint16_t m_value{};
};
struct VibrateMotor { bool is_large_motor{}; std::uint8_t value{}, adjusted_value{}; };
struct Move
{
    std::uint32_t external_device_id{};
    std::array<std::uint8_t,38> external_device_read{};
    std::array<std::uint8_t,40> external_device_write{};
    std::array<std::uint8_t,5> external_device_data{};
    bool external_device_connected{}, external_device_read_requested{}, external_device_write_requested{};
    bool calibration_requested{}, calibration_succeeded{}, magnetometer_enabled{}, orientation_enabled{};
    std::uint64_t last_velocity_update_time_us{};
    // IEEE754 storage bits: NaN payloads and signed zero are significant.
    std::array<std::uint32_t,4> quaternion{};
    std::array<std::uint32_t,3> accelerometer{}, gyro{}, prev_gyro{}, angular_acceleration{}, magnetometer{},
        prev_pos_world{}, vel_world{}, prev_vel_world{}, accel_world{}, angvel_world{}, angaccel_world{};
    std::int16_t temperature{};
};
struct Pad
{
    bool present{};
    std::uint32_t m_pad_handler{}, m_player_id{};
    bool m_buffer_cleared{true};
    std::uint32_t m_port_status{}, m_device_capability{}, m_device_type{}, m_class_type{}, m_class_profile{};
    std::uint16_t m_vendor_id{}, m_product_id{};
    std::uint64_t m_disconnection_timer{};
    std::int32_t m_pressure_intensity_button_index{-1};
    bool m_pressure_intensity_button_pressed{}, m_pressure_intensity_toggled{};
    std::uint8_t m_pressure_intensity{127};
    bool m_adjust_pressure_last{};
    std::int32_t m_analog_limiter_button_index{-1};
    bool m_analog_limiter_button_pressed{}, m_analog_limiter_toggled{}, m_analog_limiter_enabled_last{};
    std::int32_t m_orientation_reset_button_index{-1};
    std::uint64_t m_last_rumble_time_us{};
    std::uint8_t m_cable_state{}, m_battery_level{};
    std::vector<Button> m_buttons;
    std::array<AnalogStick,4> m_sticks{};
    std::array<AnalogSensor,4> m_sensors{};
    std::array<VibrateMotor,2> m_vibrate_motors{};
    std::vector<ButtonExternal> m_buttons_external;
    std::array<AnalogStickExternal,4> m_sticks_external{};
    std::size_t copilot_count{};
    Data data;
    bool ldd{};
    Data ldd_data;
    bool is_fake_pad{};
    Move move_data;
};
struct Reported
{
    std::uint16_t vendor_id{}, product_id{};
    std::uint32_t port_status{}, device_capability{}, device_type{}, pclass_type{}, pclass_profile{};
};
struct Metadata
{
    bool present{};
    std::uint32_t max_connect{};
    std::array<std::uint32_t,7> port_setting{};
    std::array<Reported,7> reported_info{};
};
struct Info { std::uint32_t now_connect{}, system_info{}; bool ignore_input{}; };
struct Gyro { bool enabled{}, active{}, reset{}; std::int32_t x{}, y{}, z{}; };
struct Thread
{
    bool present{}, qt_thread_present{}, window_present{};
    std::size_t handlers_count{};
    Info info;
    std::array<Pad,7> pads{};
    std::array<bool,7> connected{};
    std::uint32_t num_ldd_pad{}, m_mask_start_press_to_resume{};
    std::uint64_t m_track_start_press_begin_timestamp{};
    bool m_resume_emulation_flag{}, m_ps_button_pressed{}, m_home_menu_open{};
    Gyro gyro;
};
struct View
{
    Metadata metadata;
    Thread thread;
    bool enabled{}, reset{}, started{}, home_menu_requested{};
    std::string title;
};
struct Projection
{
    std::vector<std::pair<std::string,std::uint64_t>> words;
    bool operator==(const Projection&) const = default;
};
// Pure encoding only. Output changes only on success. No Native locking/service calls.
bool project(const View&, Projection&, std::string& error);
using VerifyDependencies = std::function<bool(std::uint64_t,std::string&)>;
// Intentionally unavailable in phase 1, even if a caller supplies a true callback.
bool capture(std::uint64_t generation, const VerifyDependencies&, Projection&, std::string& error);
}
