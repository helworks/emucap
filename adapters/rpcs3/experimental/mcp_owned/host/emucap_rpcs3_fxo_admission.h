// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace emucap_rpcs3::fxo_admission {
inline constexpr std::string_view pin="2d103407f8715a4feff64012bd2d195878965822";
enum class Kind {unknown,projected,host_diagnostic,typed_diagnostic,guest_state,unreviewed};
struct Rule {std::string_view family;Kind kind;std::string_view owner;std::string_view source;};
// Exact canonical families from the pinned native census, no wildcard rules.
// Two local types share raw "logged_t": the native owner must recognize their
// actual descriptors before supplying these distinct fixed logical tags.
inline constexpr std::array<Rule,197> rules={{
  {"(anonymous namespace)::jit_module_manager",Kind::projected,"jit_idle","actual static-from-birth constructor/consumer ledger, all 256 native maps empty under retained locks"},
  {"(anonymous namespace)::shared_memory_area_lock",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"(anonymous namespace)::storage_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"NullKeyboardHandler",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"SysutilEventStatus<305>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"audio::audio_fxo",Kind::projected,"NoAudio2","experimental/native_audio.cpp"},
  {"audio_out_configuration",Kind::projected,"NoAudio2","experimental/native_audio.cpp"},
  {"avc2_settings",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"avc_settings",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"avconf_manager",Kind::projected,"avconf","complete native catalog under its actual mutex and retained CPU/HLE/config/FXO writers"},
  {"awake_pushed",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"basic_mouse_handler",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"bgm_manager",Kind::projected,"BGM","host/emucap_rpcs3_bgm_state.cpp; native main-aux frozen captures"},
  {"board_storage",Kind::projected,"game_state","all native storage bytes, persistence flag and registered logical backing identity; external resource witness remains separate"},
  {"browser_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"cellNetCtl.logged_t",Kind::typed_diagnostic,"diagnostic-identity","Emu/Cell/Modules/cellNetCtl.cpp:222-234; exact native descriptor receipt required"},
  {"cell_resc_manager",Kind::projected,"video_config","complete native RESC fields under retained managed HLE and FXO lifetimes"},
  {"content_id_map",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"content_permission",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"cross_controller",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"current_trophy_name",Kind::projected,"small_metadata","complete native name under its actual mutex and retained managed writers"},
  {"default_sys_fs_container",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"disable_precomp_t",Kind::projected,"cpu_limits","complete actual native precompile-disable atomic under retained generation and lifetimes"},
  {"disc_change_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"fs_aio_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"game_exec_data",Kind::projected,"small_metadata","complete native execution metadata under retained managed HLE and FXO lifetimes"},
  {"gcm_config",Kind::projected,"gcm_config","complete native mapping/configuration fields under actual mapping mutex and retained Core/RSX/FXO boundary"},
  {"gem_camera_shared",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"hle_locks_t",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"hle_vars_save",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"http_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"id_manager::id_map<CellJpgDecSubHandle>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<HeapInfo>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<VpostInstance>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<clan::clan_request_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<commerce2_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lookup_title_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lookup_transaction_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_config_handle>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_config_service>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_config_service_listener>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_fs_object>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_io_buf>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_memory_container>",Kind::projected,"core-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_obj>",Kind::projected,"core-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_socket>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_spu_group>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<lv2_storage>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<match2_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<matching_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<memory_pool_t>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<memory_viewer_handle>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<named_thread<dmux_pamf_spu_context>>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<named_thread<ppu_thread>>",Kind::projected,"core-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<named_thread<spu_thread>>",Kind::projected,"core-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<ppu_thread>",Kind::projected,"core-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<score_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<score_transaction_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<search_object_t>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<signaling_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<sns_fb_handle_t>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<sys_vm_t>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<trophy_context_t>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<trophy_handle_t>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<tus_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<tus_transaction_ctx>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"id_manager::id_map<vdec_context>",Kind::projected,"foreign-idm","Emu/IdManager.h:281; experimental/native_lv2.cpp; host/emucap_rpcs3_foreign_idm.h"},
  {"ime_jp_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"init_pushed",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"ipc_manager<lv2_cond, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"ipc_manager<lv2_event_flag, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"ipc_manager<lv2_event_queue, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"ipc_manager<lv2_memory, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"ipc_manager<lv2_mutex, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"ipc_manager<lv2_rwlock, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"ipc_manager<lv2_sema, unsigned long>",Kind::projected,"ipc7","experimental/native_ipc.cpp"},
  {"jit_core_allocator",Kind::projected,"jit_idle","actual static-from-birth ownership and no compiler/scan/consumer history; host capacity is excluded only by this enforced profile"},
  {"last_reported_memory_stats",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_memory.cpp:19-28,397-417"},
  {"libio_sys_config",Kind::projected,"libio_state","actual initialization/PPU/queue metadata with exact retained IDM references and native mutex"},
  {"loaded_npdrm_keys",Kind::projected,"loader","host/emucap_rpcs3_npdrm_keys.cpp; native main-aux private capture"},
  {"log_t",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net.cpp:1454-1463"},
  {"lv2_config",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"lv2_fs_mount_info_map",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"lv2_memory_container",Kind::projected,"resources","experimental/native_resources.cpp"},
  {"lv2_update_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"main_ppu_module<lv2_obj>",Kind::projected,"loader","experimental/main_module_projection.h; native_prx static-profile main capture"},
  {"memory_viewer_fxo",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"msg_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"music_decode",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"music_decode2",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"music_export",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"music_state",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<NullGSRender>",Kind::projected,"NullRSX","host/emucap_rpcs3_device.cpp"},
  {"named_thread<camera_context>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<cell_audio_thread>",Kind::projected,"NoAudio2","experimental/native_audio.cpp"},
  {"named_thread<cpu_prof>",Kind::projected,"debug_workers_idle","actual disabled-from-birth native entry/finished state and no retained CPU refs, samples or inherited work"},
  {"named_thread<gdb_thread>",Kind::projected,"debug_workers_idle","actual disabled-from-birth native entry/finished state and no sockets, CPU refs, debug flags or inherited work"},
  {"named_thread<gem_config_data>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<gem_tracker>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<gun_handler>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<lv2_timer_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<mic_context>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<msg_dlg_thread_info>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<netstart_hack>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<network_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<np::np_handler>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<p2p_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<pad_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<perf_monitor>",Kind::host_diagnostic,"diagnostic","Emu/perf_monitor.hpp:6; Emu/perf_monitor.cpp:12-103; empty context, samples/logs only"},
  {"named_thread<ppu_syscall_usage>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/lv2.cpp:1244-1324; counters feed logs, syscall dispatch independent"},
  {"named_thread<progress_dialog_server>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<rsx::overlays::media_list_dialog_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<rsxaudio_backend_thread>",Kind::projected,"NoAudio2","experimental/native_audio.cpp"},
  {"named_thread<rsxaudio_data_thread>",Kind::projected,"NoAudio2","experimental/native_audio.cpp"},
  {"named_thread<signaling_handler>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<spu_llvm>",Kind::projected,"spu_compiler_idle","authoritative pre-FXO static profile, actual first return/finished state, empty SPU refs, queues and publication ledger"},
  {"named_thread<tcp_timeout_monitor>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<usb_handler_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<vk::driver_manager_t>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<vuart_av_thread>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"named_thread<watchdog_t>",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"np::dnshook",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"np::ip_address_translator",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"np::ipv6_support_state",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"np_state",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"nv4097.logged_t",Kind::typed_diagnostic,"diagnostic-identity","Emu/RSX/NV47/HW/nv4097.cpp:652-660; exact native descriptor receipt required"},
  {"osk_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"pad_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"page_fault_event_entries",Kind::projected,"page-fault","host/emucap_rpcs3_pagefault.cpp; pinned native CPU reference capture"},
  {"page_fault_notification_entries",Kind::projected,"page-fault","host/emucap_rpcs3_pagefault.cpp; ordered native notification capture"},
  {"patch_engine",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"photo_export",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"photo_import",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"png_encoder",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"ppu_far_jumps_t",Kind::projected,"PPU-dispatch","experimental/apply-dispatch-hooks.py; native_ppu static-profile capture"},
  {"ppu_function_manager",Kind::projected,"PPU-dispatch","experimental/apply-dispatch-hooks.py; immutable executable callable identities and guest base"},
  {"ppu_interpreter_rt",Kind::projected,"ppu_interpreter_state","actual constructor factory provenance, all 539 named bindings and 131072 decoder edges with current immutable profile"},
  {"ppu_linkage_info",Kind::projected,"linkage","Emu/Cell/PPUModule.cpp:160; experimental/native_prx.cpp"},
  {"ppu_patch_block_registry_t",Kind::projected,"PPU-dispatch","experimental/apply-dispatch-hooks.py; complete native patch block set"},
  {"ppu_thread_cleaner",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"ppu_toc_manager",Kind::projected,"PPU-dispatch","experimental/apply-dispatch-hooks.py; complete native guest TOC map"},
  {"progress_dialog_workaround",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"prx_names_table",Kind::projected,"PRX-names","experimental/apply-dispatch-hooks.py; full strings and resolved lookup entries"},
  {"putllc16_statistics_t",Kind::host_diagnostic,"diagnostic","Emu/Cell/SPUCommonRecompiler.cpp:5073-5083,5570-5612,8790-8791; counters feed logs only"},
  {"raw_spu_cleanup",Kind::projected,"RawNoActors","experimental/raw_spu_lease.cpp; NativeRoot retained same-capture class lease, NoRestore, no Raw/isolated actors and all six actual zero globals"},
  {"rchcnt_statistics_t",Kind::host_diagnostic,"diagnostic","Emu/Cell/SPUCommonRecompiler.cpp:5073-5087,5627-5669; counters feed logs only"},
  {"rec_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"reduced_statistics_t",Kind::host_diagnostic,"diagnostic","Emu/Cell/SPUCommonRecompiler.cpp:5073-5092,5677-5724,8817-8890; counters feed logs only"},
  {"rsx::avconf",Kind::projected,"video_config","complete native video fields including gamma bits under actual Core/RSX/FXO boundary"},
  {"rsx::dma_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"rsx::vblank_thread",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"rudp_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"save_lv2_tag",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"savedata_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sceNpBasicSendMessage_time_slots",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sceNpEulaCallbacksRegistered",Kind::projected,"small_metadata","complete native EULA flags with actual Sysutil queue/frame guard and retained managed writers"},
  {"sce_np_clans_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sce_np_sns_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sce_np_trophy_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sce_np_util_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"screenshot_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"search_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"service_event_id",Kind::projected,"service_counters","all bits of the actual local native event counter under retained config-service writers"},
  {"socket_raw_logging<raw_bind>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_close>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_getpeername>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_getsockname>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_getsockopt>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_listen>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_poll>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_recvfrom>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_select>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_sendmsg>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_sendto>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_setsockopt>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"socket_raw_logging<raw_shutdown>",Kind::host_diagnostic,"diagnostic","Emu/Cell/lv2/sys_net/lv2_socket_raw.cpp:7-23"},
  {"spu_cache",Kind::projected,"spu_compiler_idle","actual pre-FXO birth receipt, invalid file and empty payload queue with full collection flag and no detached/publication history"},
  {"spu_group_log_state_t",Kind::projected,"guest-scalar","host/emucap_rpcs3_spu_group_state.cpp; exact native local type scalar"},
  {"spu_interpreter_rt",Kind::projected,"spu_interpreter_state","actual constructor selector provenance, all 200 named bindings and 2048 decoder edges with current immutable profile"},
  {"spu_limits_t",Kind::projected,"cpu_limits","both complete native u32 limits under genuine mutex and retained generation/lifetimes; no clamp"},
  {"spu_runtime",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"ssl_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sub_display_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"sys_memory_address_table",Kind::projected,"VM-globals","host/emucap_rpcs3_vm_globals.cpp; all native allocation container references"},
  {"sys_vm_global_t",Kind::projected,"VM-globals","host/emucap_rpcs3_vm_globals.cpp; native total and static VM ID array"},
  {"syscache_info",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"system_sw_version",Kind::projected,"game_state","all bits of the actual native firmware-version value under retained CPU/loader/FXO lifetimes"},
  {"sysutil_cb_manager",Kind::projected,"callbacks","host/emucap_rpcs3_sysutil.cpp; opaque queued and active native callback continuations rejected"},
  {"thread_index_allocator",Kind::projected,"service_counters","all bits of the actual native worker counter under birth/static/finished-worker and loader lifetimes"},
  {"thread_t",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"user_info_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"usio_memory",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"utils::video_provider",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"vfs_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"video_export",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"vk::descriptors::dispatch_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
  {"voice_manager",Kind::unreviewed,"unassigned","native census only; no admission proof"},
}};
inline std::span<const Rule> catalog(){return rules;}
inline Rule classify(std::string_view family) {
  const auto it=std::lower_bound(rules.begin(),rules.end(),family,[](const Rule& r,std::string_view n){return r.family<n;});
  return it!=rules.end()&&it->family==family?*it:Rule{family,Kind::unknown,"unassigned","outside pinned census"};
}
struct Receipt {std::string_view family;uint64_t generation;uint64_t words;bool complete;};

// Defined only by the actual collecting Native Frames binding. Neither the
// catalog nor receipt admission grants this owner-local contextual authority.
class ClassContext;
bool classify(std::string_view family,ClassContext&,uint64_t generation,uint64_t serial,
              Rule& output,uint64_t& words,std::string& error);

// Inventory policy ONLY: never reads/casts/constructs a native object. A receipt
// must be supplied by the real typed backend AFTER successful complete logical
// capture, with the same held frozen generation. It is not established by a
// nonzero hash, this classifier, a diagnostic name, or an idle-thread count.
// Raw eligibility is ONLY the trusted NativeRoot producer's NoRaw/NoRestore
// class: same generation/serial, FXO Reader/IDM cut and local class mutex remain
// held through publication/FINAL. Its seven words are presence plus SIX actual
// globals. Receipt checks shape/generation, carries no transferable capability,
// and cannot establish those Native conditions or support active Raw SPUs.
// Only reviewed projection/typed-diagnostic families accept receipts. The latter
// require successful exact native descriptor recognition, never a raw name.
// Guest-state gaps,
// unreviewed families and unknown defaults always reject, even with a receipt.
// Census must be the COMPLETE real initialized native iterator inventory held
// for that generation; this API cannot prove completeness of a supplied subset.
inline bool admit(std::string_view source_pin,std::span<const std::string_view> census,
                  std::span<const Receipt> receipts,uint64_t generation,std::string& error) {
  if(source_pin!=pin||!generation){error="FXO admission requires pinned source and held nonzero frozen generation";return false;}
  std::map<std::string_view,const Receipt*> proofs;
  for(const auto& receipt:receipts) if(!proofs.emplace(receipt.family,&receipt).second) {
    error="duplicate FXO coverage receipt: "+std::string(receipt.family);return false;
  }
  std::vector<std::string_view> sorted(census.begin(),census.end());std::sort(sorted.begin(),sorted.end());
  std::string missing;
  for(std::size_t i=0;i<sorted.size();++i) {
    const auto name=sorted[i];const auto rule=classify(name);
    std::string_view reason;
    if(i&&name==sorted[i-1]) reason="duplicate native census identity";
    else if(rule.kind==Kind::unknown) reason="unknown initialized FXO";
    else if(rule.kind==Kind::unreviewed) reason="unreviewed initialized FXO";
    else if(rule.kind==Kind::guest_state) reason="guest state lacks reviewed projection";
    else if(rule.kind==Kind::projected||rule.kind==Kind::typed_diagnostic) {
      const auto it=proofs.find(name);
      if(it==proofs.end()||!it->second->complete||it->second->generation!=generation||!it->second->words)
        reason="missing/incomplete/stale typed FXO projection";
      else if(name=="raw_spu_cleanup"&&it->second->words!=7)
        reason="Raw typed FXO projection requires exactly seven words";
    }
    else if(rule.kind!=Kind::host_diagnostic) reason="unsupported FXO admission category";
    if(!reason.empty()) {
      if(!missing.empty())missing+="; ";
      missing+=std::string(name)+": "+std::string(reason);
    }
  }
  error=std::move(missing);return error.empty();
}
} // namespace emucap_rpcs3::fxo_admission
