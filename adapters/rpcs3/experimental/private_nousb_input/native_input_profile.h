// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#ifndef EMUCAP_RPCS3_NATIVE_INPUT_PROFILE_V1_H
#define EMUCAP_RPCS3_NATIVE_INPUT_PROFILE_V1_H
#include "emucap_rpcs3_pad_state.h"
#include <mutex>
#include <memory>

class pad_thread;
class mouse_gyro_handler;
struct Pad;
struct pad_info;

namespace emucap_rpcs3::native_input_profile
{
// Process-local provenance, never a serialized pointer or an admission receipt.
class BirthSeal
{
    std::mutex mutex_;
    std::string configuration_;
    const void* owner_{};
    bool established_{}, poisoned_{};
public:
    bool establish(const std::string&,std::string&);
    bool claim(const void*,const std::string&,std::string&);
    bool valid(const void*,const std::string&,std::string&);
    // Construction/teardown identity only; never a current-configuration proof.
    bool owns(const void*,std::string&);
    bool retire(const void*,std::string&);
    void revoke();
};
bool requested();
// NoUSB/MCP callers still need their own retained class/producer lifetimes.
bool verify_current_v1(std::string& error);
const char* selected_runtime_abi_v1();
inline constexpr const char* runtime_abi="emucap-private-input-before-backup-v1";
bool select_before_backup_v1(std::string& error);
bool confirm_static_seal_v1(std::string& error);
void finish_birth_v1(pad_thread&);
// Serialize the real SaveSettings body with selection. Ordinary cold-init save
// is allowed before selection; every later settings save is unsupported.
class ConfigWriterV1
{
    std::unique_lock<std::mutex> lock_;
public:
    ConfigWriterV1();
    ConfigWriterV1(const ConfigWriterV1&)=delete;
    ConfigWriterV1& operator=(const ConfigWriterV1&)=delete;
};
// Used only to initialize newly constructed Native backing, never at capture.
pad_state::Data neutral_birth_data_v1();
// One actual Native device factory, shared by the worker and SDK regression.
std::shared_ptr<Pad> make_pad_v1(std::uint32_t port);
class CreatorV1
{
    bool active_{};
public:
    CreatorV1();
    ~CreatorV1();
    CreatorV1(const CreatorV1&)=delete;
    CreatorV1& operator=(const CreatorV1&)=delete;
};
// Only the exact main_application creator may claim an object before publication.
void claim_birth_v1(pad_thread*,void* qt_thread,void* window);
void retire_v1(pad_thread*);
bool run_private_v1(pad_thread&);
// Unsupported writers terminate before their first effect in the opt-in profile.
// Ordinary Native mode executes the unmodified bodies.
void reject_external_v1(const char* locus);
// Typed copies require a real retained FXO/producer lease and g_pad_mutex held by
// the caller. They do not grant that lease or an admission receipt themselves.
struct Reader
{
    static void copy(const Pad&,pad_state::Pad&);
    static void copy(const mouse_gyro_handler&,pad_state::Gyro&);
    static void copy(const pad_thread&,pad_state::Thread&);
    static void copy(const pad_info&,pad_state::Metadata&);
    static void copy_globals(pad_state::View&);
    static void initialize(pad_thread&);
};
}
#endif
