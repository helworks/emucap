// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "emucap_rpcs3_device.h"
#include "Emu/RSX/Core/RSXContext.h"
#include "Emu/RSX/Core/RSXFrameBuffer.h"
#include "Emu/RSX/RSXZCULL.h"
#ifndef EMUCAP_DEVICE_COMPONENT_TEST
#include "Emu/RSX/RSXThread.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/RSX/Null/NullGSRender.h"
#endif
#include "Emu/RSX/rsx_methods.h"
#include "emucap_rpcs3_rsx.h"
#include <algorithm>
#include <typeinfo>

namespace emucap_rpcs3::device {
namespace {
// Maximum output: 16 MiB. Reject oversized inventories, never truncate them.
constexpr size_t max_words = 4 * 1024 * 1024;
struct Writer {
    std::vector<uint32_t> words;
    bool valid = true;
    void word(uint32_t x) {
        if (words.size() < max_words) words.push_back(x);
        else valid = false;
    }
    template<class T> void scalar(T x) { word(static_cast<uint32_t>(x)); }
    void wide(uint64_t x) { word(static_cast<uint32_t>(x)); word(static_cast<uint32_t>(x >> 32)); }
    template<class Sequence> void sequence(const Sequence& x) {
        if (x.size() > max_words) { valid = false; return; }
        word(static_cast<uint32_t>(x.size()));
        for (const auto& value : x) scalar(value);
    }
    size_t section(uint32_t tag, Presence presence) {
        word(tag); scalar(presence); word(0); return words.size();
    }
    void end(size_t start) {
        if (valid) words[start - 1] = static_cast<uint32_t>(words.size() - start);
    }
};

void surface(Writer& w, const ::rsx::gcm_framebuffer_info& s, bool depth)
{
    // The format enums lack native initializers. Only a bound surface proves
    // that its appropriate format has been assigned. Never read the other enum.
    const bool bound = s.address && s.pitch;
    w.scalar(bound ? Presence::present : Presence::absent);
    w.word(s.address); w.word(s.pitch); w.scalar(s.width); w.scalar(s.height);
    w.scalar(s.bpp); w.scalar(s.samples); w.word(s.range.start); w.word(s.range.end);
    if (bound) {
        if (depth) w.scalar(s.depth_format);
        else w.scalar(s.color_format);
    }
}

bool fail(std::string& error, const char* reason) { error = reason; return false; }
}

bool project_reports(const ReportInventory& s, ReportProjection& output, std::string& error)
{
    if (s.kind != ControllerKind::software)
        return fail(error, "RSX ZCULL: controller backend is unknown");
    if (s.queries.size() != 2048 || s.statistics.size() != 8192 ||
        s.free_queries.size() > s.queries.size() || s.writes.size() > 8192 || s.statistics_tag >= 8192)
        return fail(error, "RSX ZCULL: invalid/incomplete bounded controller inventory");
    if (s.timed_pending && !s.writes.empty())
        return fail(error, "RSX ZCULL: timed pending reports lack a logical clock projection");
    if (s.conditional_sources.size() > 2048)
        return fail(error, "RSX ZCULL: too many conditional query references");
    auto query_id = [&](const auto* pointer) -> uint32_t {
        if (!pointer) return 0;
        for (size_t i = 0; i < s.queries.size(); ++i)
            if (pointer == &s.queries[i]) return static_cast<uint32_t>(i + 1);
        return UINT32_MAX;
    };
    auto writer_id = [&](const auto* pointer) -> uint32_t {
        if (!pointer) return 0;
        for (size_t i = 0; i < s.writes.size(); ++i)
            if (pointer == &s.writes[i]) return static_cast<uint32_t>(i + 1);
        return UINT32_MAX;
    };
    const auto current = query_id(s.current);
    if (current == UINT32_MAX || s.queries_active != (current != 0) ||
        (current && !s.queries[current - 1].active))
        return fail(error, "RSX ZCULL: unknown/inconsistent current query reference");
    if (s.critical_reports > s.writes.size())
        return fail(error, "RSX ZCULL: unexplained critical report work");
    std::array<bool, 2048> free{}, referenced{};
    if (current) referenced[current - 1] = true;
    Writer w;
    w.word(0x5a43554c); w.word(1); w.scalar(s.kind);
    w.scalar(s.enabled); w.scalar(s.surface_active); w.scalar(s.stats_enabled);
    w.scalar(s.zpass_enabled); w.scalar(s.queries_active);
    w.word(current); w.word(s.statistics_tag); w.wide(s.sync_tag); w.wide(s.timer);
    w.word(static_cast<uint32_t>(s.free_queries.size()));
    for (const auto* query : s.free_queries) {
        const auto id = query_id(query);
        if (!id || id == UINT32_MAX || free[id - 1])
            return fail(error, "RSX ZCULL: unknown/duplicate free query reference");
        free[id - 1] = true;
        w.word(id);
    }
    w.word(static_cast<uint32_t>(s.writes.size()));
    for (size_t i = 0; i < s.writes.size(); ++i) {
        const auto& write = s.writes[i];
        const auto query = query_id(write.query), forwarder = writer_id(write.forwarder);
        if (query == UINT32_MAX || forwarder == UINT32_MAX ||
            (forwarder && forwarder <= i + 1) || (write.sink && write.counter_tag >= 8192))
            return fail(error, "RSX ZCULL: unknown/cyclic report query or forwarder reference");
        if (query) {
            if (!s.queries[query - 1].pending)
                return fail(error, "RSX ZCULL: report refers to a nonpending query");
            referenced[query - 1] = true;
        }
        w.word(write.type); w.word(write.counter_tag); w.wide(write.sync_tag);
        w.word(query); w.word(forwarder); w.scalar(write.sink);
        w.sequence(write.sink_alias);
    }
    w.word(static_cast<uint32_t>(s.conditional_sources.size()));
    for (const auto* query : s.conditional_sources) {
        const auto id = query_id(query);
        if (!id || id == UINT32_MAX || free[id - 1])
            return fail(error, "RSX ZCULL: unresolved conditional query reference");
        referenced[id - 1] = true;
        w.word(id);
    }
    w.word(static_cast<uint32_t>(s.queries.size()));
    for (size_t i = 0; i < s.queries.size(); ++i) {
        const auto& query = s.queries[i];
        // Never query a driver, even for software: pending draw results have not
        // been materialized in native memory. An initialized zero is not proof.
        if (query.driver_handle)
            return fail(error, "RSX ZCULL: GPU query handle has no pure backing projection");
        if ((query.pending || query.active) && query.num_draws)
            return fail(error, "RSX ZCULL: pending/active draw result is unknown");
        if ((free[i] && (query.pending || query.active || referenced[i])) ||
            (!free[i] && !referenced[i]) ||
            (query.active && (current != i + 1 || query.pending)))
            return fail(error, "RSX ZCULL: inconsistent query ownership/lifecycle");
        w.word(query.result); w.word(query.num_draws); w.word(query.data_type);
        w.wide(query.sync_tag); w.scalar(query.pending); w.scalar(query.active); w.scalar(query.owned);
        // query.timestamp is a host scheduling clock. For any supported active
        // zero-draw query it cannot affect result selection; free values stale.
    }
    w.word(static_cast<uint32_t>(s.statistics.size()));
    for (const auto& stat : s.statistics) { w.word(stat.result); w.word(stat.flags); }
    w.word(s.critical_reports);
    for (size_t location = 0; location < 2; ++location) {
        w.scalar(s.pages_accessed[location]);
        if (s.pages[location].size() > 8192)
            return fail(error, "RSX ZCULL: too many report pages");
        auto pages = s.pages[location];
        std::sort(pages.begin(), pages.end(), [](const auto& a, const auto& b) { return a.address < b.address; });
        w.word(static_cast<uint32_t>(pages.size()));
        for (size_t i = 0; i < pages.size(); ++i) {
            if (i && pages[i - 1].address == pages[i].address)
                return fail(error, "RSX ZCULL: duplicate report page identity");
            w.word(pages[i].address); w.word(pages[i].protection); w.word(pages[i].references);
        }
    }
    if (!w.valid) return fail(error, "RSX ZCULL: report inventory exceeds bounded capacity");
    ReportProjection result{std::move(w.words), static_cast<uint32_t>(s.writes.size())};
    output = std::move(result); error.clear(); return true;
}

bool project(const Inventory& s, const FrozenBoundary& b,
    std::vector<uint32_t>& output, std::string& error)
{
    if (!b.all_writers_excluded) return fail(error, "RSX: every writer must be excluded at the shared frozen generation");
    if (!b.workers_acknowledged) return fail(error, "RSX: unacknowledged independent worker");
    if (b.phase != Phase::ready && b.phase != Phase::initialized)
        return fail(error, "RSX: unknown lifecycle phase");
    if (s.initialized != (b.phase == Phase::initialized))
        return fail(error, "RSX: lifecycle phase does not match native initialization");
    if ((b.phase == Phase::ready && s.observed_backend != Backend::absent) ||
        (b.phase == Phase::initialized && s.observed_backend != Backend::null_software))
        return fail(error, "RSX: observed backend is unknown; caller coherence assertions cannot grant success");
    if (b.phase == Phase::initialized && (!s.rsx_ack || !s.rsx_lock))
        return fail(error, "RSX: external_interrupt_ack and held external_interrupt_lock required after Run");
    if (s.unsupported_private_state) return fail(error, "RSX: private ZCULL/backend/GPU state has no pure projection");
    if (s.pending_work || s.draw.rendering || s.queued_in_progress)
        return fail(error, "RSX: active work, FIFO cache/flattening, or pending backend operations");
    if (s.unknown_reference) return fail(error, "RSX: unresolved native object reference");
    if ((s.initialized && s.report_presence != Presence::present) ||
        (s.report_presence != Presence::present && s.report_presence != Presence::absent) ||
        (s.report_presence == Presence::present && (s.reports.words.size() < 3 ||
            s.reports.words[0] != 0x5a43554c || s.reports.words[1] != 1)) ||
        s.async_pending != s.reports.pending_count)
        return fail(error, "RSX: missing controller projection or unexplained pending work");
    if (s.context.display_buffers_count > 8 || s.context.current_display_buffer >= 8)
        return fail(error, "RSX: invalid display buffer count/index");
    if (s.vertex_push.size() != 16 || s.color_surfaces.size() != 4)
        return fail(error, "RSX: incomplete native vertex/surface inventory");
    if (s.fifo.presence != Presence::absent && s.fifo.presence != Presence::present)
        return fail(error, "RSX: unknown FIFO presence");

    Writer w;
    w.word(0x52535844); w.word(2); w.scalar(b.phase); w.scalar(s.observed_backend);
    auto start = w.section(1, Presence::present);
    std::vector<uint32_t> bank;
    if (!emucap_rpcs3::rsx::capture_method_bank(s.methods, bank, error)) return false;
    w.sequence(bank);
    w.word(static_cast<uint32_t>(s.methods.register_vertex_info.size()));
    for (const auto& v : s.methods.register_vertex_info) {
        w.scalar(v.frequency); w.scalar(v.stride); w.scalar(v.size); w.scalar(v.type);
        w.sequence(v.data);
    }
    w.end(start);

    start = w.section(2, s.fifo.presence);
    w.word(s.fifo_return); w.word(s.saved_return); w.word(s.restore_point);
    w.word(s.restore_command); w.word(s.restore_count); w.wide(s.new_get_put);
    w.scalar(s.fifo_again); w.scalar(s.thread_running);
    if (s.fifo.presence == Presence::present) {
        w.word(s.fifo.get); w.word(s.fifo.command); w.word(s.fifo.remaining);
        w.word(s.fifo.command_reg); w.word(s.fifo.command_inc); w.word(s.fifo.args_address);
        w.word(s.fifo.watch_address); w.word(s.fifo.watch_compare);
    }
    w.end(start);

    const bool push_empty = s.element_push.empty() && std::all_of(s.vertex_push.begin(), s.vertex_push.end(),
        [](const auto& v) { return v.data.empty() && !v.vertex_count && !v.dword_count; });
    start = w.section(3, push_empty ? Presence::empty : Presence::present);
    w.word(static_cast<uint32_t>(s.vertex_push.size()));
    for (const auto& v : s.vertex_push) {
        w.word(v.attr); w.word(v.size); w.scalar(v.type); w.word(v.vertex_count);
        w.word(v.dword_count); w.sequence(v.data);
    }
    w.sequence(s.element_push);
    w.end(start);

    const auto& d = s.draw;
    start = w.section(4, d.ranges.empty() && d.barriers.empty() && d.inline_words.empty() ? Presence::empty : Presence::present);
    w.word(d.range_index); w.word(d.execution_index); w.word(d.barrier_mask);
    w.word(d.primitive); w.word(d.command);
    w.scalar(d.immediate); w.scalar(d.disjoint); w.scalar(d.primitive_barrier);
    w.scalar(d.rendering); w.scalar(d.trivial_instanced);
    if (d.ranges.size() > max_words / 3 || d.barriers.size() > max_words / 9)
        return fail(error, "RSX: draw inventory exceeds bounded projection capacity");
    w.word(static_cast<uint32_t>(d.ranges.size()));
    for (const auto& range : d.ranges) {
        w.word(range.command_data_offset); w.word(range.first); w.word(range.count);
    }
    w.word(static_cast<uint32_t>(d.barriers.size()));
    for (const auto& barrier : d.barriers) {
        w.word(barrier.draw_id); w.wide(barrier.timestamp); w.word(barrier.address);
        w.word(barrier.index); w.word(barrier.arg0); w.word(barrier.arg1);
        w.word(barrier.flags); w.scalar(barrier.type);
    }
    w.sequence(d.inline_words);
    w.end(start);

    const auto& c = s.context;
    start = w.section(5, Presence::present);
    w.word(c.dma_address); w.word(c.device_addr); w.word(c.label_addr);
    w.word(c.main_mem_size); w.word(c.local_mem_size); w.word(c.rsx_event_port); w.word(c.driver_info);
    // Include both full maps, including upper entries and reverse aliases.
    w.word(static_cast<uint32_t>(c.iomap_table.ea.size()));
    for (const auto& entry : c.iomap_table.ea) w.word(entry.load());
    w.word(static_cast<uint32_t>(c.iomap_table.io.size()));
    for (const auto& entry : c.iomap_table.io) w.word(entry.load());
    w.word(static_cast<uint32_t>(std::size(c.tiles)));
    for (const auto& tile : c.tiles) {
        w.scalar(tile.bound ? Presence::present : Presence::absent);
        if (!tile.bound) continue; // Other fields are indeterminate before bind.
        w.word(tile.location); w.word(tile.offset); w.word(tile.size); w.word(tile.pitch);
        w.word(tile.comp); w.word(tile.base); w.word(tile.bank);
    }
    w.word(static_cast<uint32_t>(std::size(c.zculls)));
    for (const auto& z : c.zculls) {
        w.scalar(z.bound ? Presence::present : Presence::absent);
        if (!z.bound) continue;
        w.word(z.offset); w.word(z.width); w.word(z.height); w.word(z.cullStart);
        w.word(z.zFormat); w.word(z.aaFormat); w.word(z.zcullDir); w.word(z.zcullFormat);
        w.word(z.sFunc); w.word(z.sRef); w.word(z.sMask);
    }
    w.word(c.display_buffers_count); w.word(c.current_display_buffer);
    w.word(static_cast<uint32_t>(std::size(c.display_buffers)));
    for (const auto& display : c.display_buffers) {
        w.word(display.offset); w.word(display.pitch); w.word(display.width); w.word(display.height);
    }
    w.end(start);

    start = w.section(6, s.initialized ? Presence::present : Presence::uninitialized);
    if (s.initialized) {
        for (const auto& color : s.color_surfaces) surface(w, color, false);
        surface(w, s.depth_surface, true);
        const auto& f = s.framebuffer;
        w.scalar(f.width); w.scalar(f.height);
        w.sequence(f.color_addresses); w.sequence(f.color_pitch); w.sequence(f.actual_color_pitch);
        w.sequence(f.color_write_enabled);
        w.word(f.zeta_address); w.word(f.zeta_pitch); w.word(f.actual_zeta_pitch); w.scalar(f.zeta_write_enabled);
        w.scalar(f.target); w.scalar(f.color_format); w.scalar(f.depth_format);
        w.scalar(f.aa_mode); w.scalar(f.raster_type);
        w.word(f.aa_factors[0]); w.word(f.aa_factors[1]); w.scalar(f.ignore_change);
    }
    w.end(start);

    start = w.section(7, Presence::present);
    w.scalar(s.zcull_active); w.scalar(s.in_begin_end); w.scalar(s.hle);
    w.scalar(s.second_vhandler); w.scalar(s.requested_vsync); w.wide(c.unsent_gcm_events.load());
    w.scalar(s.conditional_enabled); w.scalar(s.conditional_failed); w.scalar(s.conditional_reserved);
    w.word(s.conditional_address); w.wide(s.conditional_sync);
    w.word(s.flip_status); w.word(s.flip_requests); w.word(s.async_buffer);
    w.wide(s.vblank_count); w.wide(s.vblank_at_flip); w.wide(s.flip_notifications);
    w.wide(s.flip_index);
    w.word(s.flip_handler); w.word(s.user_handler); w.word(s.vblank_handler); w.word(s.queue_handler);
    w.word(s.interrupt_thread_id);
    w.scalar(s.flip_queue.empty() ? Presence::empty : Presence::present);
    w.sequence(s.flip_queue);
    w.word(s.queued_buffer); w.scalar(s.queued_skip); w.scalar(s.queued_emu); w.scalar(s.queued_in_progress);
    w.end(start);
    start = w.section(8, s.report_presence);
    w.word(s.async_pending);
    if (s.report_presence == Presence::present) w.sequence(s.reports.words);
    w.end(start);
    if (!w.valid) return fail(error, "RSX: inventory exceeds bounded projection capacity");
    output = std::move(w.words);
    error.clear();
    return true;
}
} // namespace emucap_rpcs3::device

bool rsx::reports::ZCULL_control::emucap_capture_reports(std::span<occlusion_query_info* const> sources,
    emucap_rpcs3::device::ReportProjection& output, std::string& error) const
{
    using namespace emucap_rpcs3::device;
    // Derived GL/Vulkan controllers can retain private GPU work even with zero
    // driver handles. Exact dynamic type, never a caller-provided assertion.
    if (typeid(*this) != typeid(ZCULL_control)) {
        error = "RSX ZCULL: derived GPU/unknown controller is unsupported";
        return false;
    }
    if (m_free_occlusion_pool.size() > 2048 || m_pending_writes.size() > 8192 ||
        m_locked_pages[0].size() > 8192 || m_locked_pages[1].size() > 8192) {
        error = "RSX ZCULL: native controller exceeds bounded inventory capacity";
        return false;
    }
    ReportInventory s;
    s.kind = ControllerKind::software;
    s.queries = m_occlusion_query_data; s.writes = m_pending_writes; s.statistics = m_statistics_map;
    s.current = m_current_task; s.conditional_sources = sources;
    // Pop only a local copy, preserving the native LIFO allocation order.
    auto pool = m_free_occlusion_pool;
    std::vector<occlusion_query_info*> free_queries;
    while (!pool.empty()) { free_queries.push_back(pool.top()); pool.pop(); }
    s.free_queries = free_queries;
    s.enabled = unit_enabled; s.surface_active = surface_active; s.stats_enabled = stats_enabled;
    s.zpass_enabled = zpass_count_enabled; s.queries_active = host_queries_active;
    s.statistics_tag = m_statistics_tag_id; s.sync_tag = m_sync_tag; s.timer = m_timer;
    s.timed_pending = !m_pending_writes.empty() && (m_tsc || m_next_tsc);
    const auto critical = m_critical_reports_in_flight.load();
    if (critical < 0) { error = "RSX ZCULL: negative pending critical report count"; return false; }
    s.critical_reports = static_cast<uint32_t>(critical);
    for (size_t i = 0; i < 2; ++i) {
        s.pages_accessed[i] = m_pages_accessed[i].load();
        if (!m_locked_pages[i].empty()) {
            // has_refs() only proves >0 versus <=0, not the exact count. Never
            // manufacture zero reference counts from that boolean predicate.
            error = "RSX ZCULL: protected report page reference count is not observable";
            return false;
        }
    }
    return project_reports(s, output, error);
}

#ifndef EMUCAP_DEVICE_COMPONENT_TEST
bool rsx::thread::emucap_capture_device(const emucap_rpcs3::device::FrozenBoundary& boundary,
    std::vector<uint32_t>& output, std::string& error) const
{
    using namespace emucap_rpcs3::device;
    // Check the contract before any non-atomic traversal. No attempt to acquire
    // locks, service a query, drain a queue, or synchronize workers here.
    if (!boundary.all_writers_excluded || !boundary.workers_acknowledged) {
        error = "RSX: caller must hold shared frozen boundary and every worker acknowledgement";
        return false;
    }
    const auto* null_renderer = dynamic_cast<const NullGSRender*>(this);
    if (!null_renderer ||
        (typeid(*this) != typeid(NullGSRender) && typeid(*this) != typeid(named_thread<NullGSRender>)) ||
        null_renderer->m_context) {
        error = "RSX: renderer/backing is not the supported context-free native Null renderer";
        return false;
    }
    const auto& regs = ::rsx::method_registers;
    const auto& d = regs.current_draw_clause;
    Inventory view{regs, *this, m_draw_processor.m_vertex_push_buffers,
        m_draw_processor.element_push_buffer(), {}, m_surface_info,
        m_depth_surface_info, m_framebuffer_layout, m_queued_flip.buffer_queue};
    view.draw = {{d.draw_command_ranges.data(), d.draw_command_ranges.size()},
        {d.draw_command_barriers.data(), d.draw_command_barriers.size()},
        {d.inline_vertex_array.data(), d.inline_vertex_array.size()},
        d.current_range_index, d.last_execution_barrier_index, d.draw_command_barrier_mask,
        static_cast<uint32_t>(d.primitive), static_cast<uint32_t>(d.command),
        d.is_immediate_draw, d.is_disjoint_primitive, d.primitive_barrier_enable,
        d.is_rendering, d.is_trivial_instanced_draw};
    view.fifo_return = fifo_ret_addr; view.saved_return = saved_fifo_ret;
    view.restore_point = restore_point; view.restore_command = restore_fifo_cmd;
    view.restore_count = restore_fifo_count; view.new_get_put = new_get_put.load();
    view.fifo_again = !!(state & cpu_flag::again); view.thread_running = rsx_thread_running.load();
    view.initialized = is_initialized.load() != 0;
    view.observed_backend = view.initialized ? Backend::null_software : Backend::absent;
    view.rsx_ack = external_interrupt_ack.load(); view.rsx_lock = external_interrupt_lock.load() != 0;
    view.unsupported_private_state = !!m_host_dma_ctrl || cond_render_ctrl.hw_cond_active ||
        std::any_of(fs_sampler_state.begin(), fs_sampler_state.end(), [](const auto& p) { return !!p; }) ||
        std::any_of(vs_sampler_state.begin(), vs_sampler_state.end(), [](const auto& p) { return !!p; }) ||
        (serialized && !view.initialized);
    const auto async_count = async_tasks_pending.load();
    if (async_count < 0) { error = "RSX: negative async work count"; return false; }
    view.async_pending = static_cast<uint32_t>(async_count);
    view.pending_work = sync_point_request.load() ||
        m_flattener.is_enabled() || !!m_eng_interrupt_mask;
    view.unknown_reference = (!!ctrl != !!dma_address) || (ctrl && ctrl != vm::_ptr<RsxDmaControl>(dma_address)) ||
        !m_ctx || m_ctx->register_state != &regs || m_ctx->rsxthr != this;
    if (zcull_ctrl) {
        if (!zcull_ctrl->emucap_capture_reports(cond_render_ctrl.eval_sources, view.reports, error)) return false;
        view.report_presence = Presence::present;
    } else if (!cond_render_ctrl.eval_sources.empty()) {
        error = "RSX: conditional query sources have no controller";
        return false;
    }
    if (fifo_ctrl) {
        const auto& f = *fifo_ctrl;
        view.fifo = {Presence::present, f.m_internal_get, f.m_cmd, f.m_remaining_commands,
            f.m_command_reg, f.m_command_inc, f.m_args_ptr, f.m_memwatch_addr, f.m_memwatch_cmp};
        // This cache may contain guest command words stale relative to RAM.
        // Until projected logically, its presence is an explicit unsupported gap.
        view.pending_work |= f.m_cache_size != 0;
        view.unknown_reference |= f.m_thread != this || f.m_iotable != &iomap_table || f.m_ctrl != ctrl;
    }
    view.zcull_active = zcull_surface_active; view.in_begin_end = in_begin_end; view.hle = isHLE;
    view.second_vhandler = enable_second_vhandler.load(); view.requested_vsync = requested_vsync.load();
    view.conditional_enabled = cond_render_ctrl.enabled; view.conditional_failed = cond_render_ctrl.eval_failed;
    view.conditional_reserved = cond_render_ctrl.reserved; view.conditional_address = cond_render_ctrl.eval_address;
    view.conditional_sync = cond_render_ctrl.eval_sync_tag;
    view.flip_status = flip_status; view.flip_requests = static_cast<uint32_t>(async_flip_requested.load());
    view.async_buffer = async_flip_buffer; view.queued_buffer = m_queued_flip.buffer;
    view.queued_skip = m_queued_flip.skip_frame; view.queued_emu = m_queued_flip.emu_flip;
    view.queued_in_progress = m_queued_flip.in_progress;
    view.vblank_count = vblank_count.load(); view.vblank_at_flip = vblank_at_flip;
    view.flip_notifications = flip_notification_count;
    view.flip_index = int_flip_index;
    view.flip_handler = flip_handler.addr(); view.user_handler = user_handler.addr();
    view.vblank_handler = vblank_handler.addr(); view.queue_handler = queue_handler.addr();
    view.interrupt_thread_id = intr_thread ? intr_thread->id : 0;
    view.unknown_reference |= intr_thread && !view.interrupt_thread_id;
    return project(view, boundary, output, error);
}

bool emucap_rpcs3::device::capture(const ::rsx::thread& thread, const FrozenBoundary& boundary,
    std::vector<uint32_t>& output, std::string& error)
{
    return thread.emucap_capture_device(boundary, output, error);
}
#endif
