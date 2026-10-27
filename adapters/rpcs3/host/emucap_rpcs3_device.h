// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <array>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace rsx {
class thread;
struct rsx_state;
struct GCM_context;
struct push_buffer_vertex_info;
struct framebuffer_layout;
struct gcm_framebuffer_info;
struct draw_range_t;
struct barrier_t;
namespace reports {
class ZCULL_control;
struct occlusion_query_info;
struct queued_report_write;
struct query_stat_counter;
}
}

namespace emucap_rpcs3::device {
enum class Phase : uint32_t { ready = 1, initialized = 2 };
enum class Presence : uint32_t { uninitialized = 0, absent = 1, empty = 2, present = 3 };
enum class Backend : uint32_t { unknown = 0, absent = 1, guest_memory_coherent = 2, null_software = 3 };

// This is a caller contract, not a scheduler or a quiescence detector. The caller
// pins lifetimes and excludes EVERY writer (CPU/HLE, RSX, vblank, mappings, DMA,
// backend callbacks and other workers) for the SAME CPU/RAM/kernel generation.
// Keep that exclusion held until capture returns. An ack alone is insufficient.
struct FrozenBoundary {
    Phase phase = Phase::ready;
    uint64_t generation = 0; // Validation metadata; not part of guest projection.
    bool all_writers_excluded = false;
    bool workers_acknowledged = false;
    Backend backend = Backend::unknown; // Legacy hint; NEVER establishes backing proof.
};

enum class ControllerKind : uint32_t { unknown = 0, software = 1 };
struct ReportPage { uint32_t address, protection, references; };
struct ReportInventory {
    ControllerKind kind = ControllerKind::unknown;
    std::span<const ::rsx::reports::occlusion_query_info> queries;
    std::span<const ::rsx::reports::queued_report_write> writes;
    std::span<const ::rsx::reports::query_stat_counter> statistics;
    std::span<::rsx::reports::occlusion_query_info* const> free_queries; // top first
    const ::rsx::reports::occlusion_query_info* current = nullptr;
    std::span<::rsx::reports::occlusion_query_info* const> conditional_sources;
    std::array<std::vector<ReportPage>, 2> pages;
    std::array<bool, 2> pages_accessed{};
    uint32_t critical_reports = 0, statistics_tag = 0;
    uint64_t sync_tag = 0, timer = 0;
    bool enabled = false, surface_active = false, stats_enabled = false;
    bool zpass_enabled = false, queries_active = false;
    bool timed_pending = false;
};
struct ReportProjection {
    std::vector<uint32_t> words;
    uint32_t pending_count = 0;
};
bool project_reports(const ReportInventory&, ReportProjection&, std::string&);

// Borrowed typed native views. No pointer, padding, capacity or cache ID enters
// the canonical stream. Only the native const accessor may attest this inventory
// for a live thread; public views also permit isolated real-native-type tests.
struct DrawInventory {
    std::span<const ::rsx::draw_range_t> ranges;
    std::span<const ::rsx::barrier_t> barriers;
    std::span<const uint32_t> inline_words;
    uint32_t range_index = 0, execution_index = 0, barrier_mask = 0;
    uint32_t primitive = 0, command = 0;
    bool immediate = false, disjoint = false, primitive_barrier = false;
    bool rendering = false, trivial_instanced = false;
};

struct FifoInventory {
    Presence presence = Presence::absent;
    uint32_t get = 0, command = 0, remaining = 0;
    uint32_t command_reg = 0, command_inc = 0, args_address = 0;
    uint32_t watch_address = 0, watch_compare = 0;
};

struct Inventory {
    const ::rsx::rsx_state& methods;
    const ::rsx::GCM_context& context;
    std::span<const ::rsx::push_buffer_vertex_info> vertex_push;
    std::span<const uint32_t> element_push;
    DrawInventory draw;
    std::span<const ::rsx::gcm_framebuffer_info> color_surfaces;
    const ::rsx::gcm_framebuffer_info& depth_surface;
    const ::rsx::framebuffer_layout& framebuffer;
    const std::deque<uint32_t>& flip_queue;
    FifoInventory fifo;
    uint32_t fifo_return = 0, saved_return = 0, restore_point = 0;
    uint32_t restore_command = 0, restore_count = 0;
    uint64_t new_get_put = 0;
    bool fifo_again = false, thread_running = false;
    bool initialized = false, rsx_ack = false, rsx_lock = false;
    Backend observed_backend = Backend::unknown;
    Presence report_presence = Presence::absent;
    ReportProjection reports;
    uint32_t async_pending = 0;
    bool unsupported_private_state = true, pending_work = true;
    bool unknown_reference = true;
    bool zcull_active = false, in_begin_end = false, hle = false;
    bool second_vhandler = false, requested_vsync = false;
    bool conditional_enabled = false, conditional_failed = false, conditional_reserved = false;
    uint32_t conditional_address = 0;
    uint64_t conditional_sync = 0;
    uint32_t flip_status = 0, flip_requests = 0, async_buffer = 0;
    uint32_t queued_buffer = 0;
    bool queued_skip = false, queued_emu = false, queued_in_progress = false;
    uint64_t vblank_count = 0, vblank_at_flip = 0, flip_notifications = 0;
    uint64_t flip_index = 0;
    uint32_t flip_handler = 0, user_handler = 0, vblank_handler = 0, queue_handler = 0;
    uint32_t interrupt_thread_id = 0;
};

// Schema 2: fixed-order sections, each [tag, typed presence, payload-word-count,
// payload...]. Scalars are exact u32 words, u64 low then high; sequences carry
// explicit lengths and retain native order. Encode words little-endian if writing
// bytes. Output is replaced only on success; an error never yields a partial hash.
bool project(const Inventory&, const FrozenBoundary&, std::vector<uint32_t>&, std::string&);
bool capture(const ::rsx::thread&, const FrozenBoundary&, std::vector<uint32_t>&, std::string&);
}
