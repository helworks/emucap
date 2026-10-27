// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/RSX/Core/RSXContext.h"
#include "Emu/RSX/Core/RSXFrameBuffer.h"
#include "Emu/RSX/RSXZCULL.h"
#include "Emu/RSX/rsx_methods.h"
#include "emucap_rpcs3_device.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <algorithm>

// Only process scaffolding for native header inlines. No emulator/services start.
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid() { return 1; } }
// Native controller destructor runs normally for the empty controller. These
// fatal environment guards prove it never needs VM protection or contention.
namespace vm { u8* const g_base_addr = nullptr; }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-noreturn"
namespace utils { void memory_protect(void*, usz, protection) { std::abort(); } }
namespace utils { long get_page_size() { std::abort(); } }
void shared_mutex::imp_lock(u32) { std::abort(); }
void shared_mutex::imp_unlock(u32) { std::abort(); }
#pragma clang diagnostic pop
namespace fmt {
[[noreturn]] void raw_range_error(std::source_location, usz, usz) { std::abort(); }
[[noreturn]] void raw_verify_error(std::source_location, const char8_t*, usz) { std::abort(); }
}

using namespace emucap_rpcs3::device;
static unsigned checks;
static void check(bool condition, const char* message)
{
    ++checks;
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

int main()
{
    ::rsx::reports::ZCULL_control controller;
    ReportProjection empty_reports, repeat_reports;
    std::string report_error;
    check(controller.emucap_capture_reports({}, empty_reports, report_error),
          "actual native software controller const capture succeeds");
    check(controller.emucap_capture_reports({}, repeat_reports, report_error) &&
          repeat_reports.words == empty_reports.words && !repeat_reports.pending_count,
          "actual native software controller repeated capture is stable/nonmutating");
    struct UnknownController : ::rsx::reports::ZCULL_control {} unknown_controller;
    check(!unknown_controller.emucap_capture_reports({}, repeat_reports, report_error),
          "unknown derived controller fails even when initialized empty");
    // Value initialization supplies defined empty native objects. Real native
    // rsx_iomap_table constructor is extracted from the pin by test-device.sh.
    auto context = std::make_unique<::rsx::GCM_context>();
    ::rsx::rsx_state methods;
    std::array<::rsx::push_buffer_vertex_info, 16> push;
    std::array<::rsx::gcm_framebuffer_info, 4> colors{};
    ::rsx::gcm_framebuffer_info depth{};
    ::rsx::framebuffer_layout layout{};
    std::deque<uint32_t> flips;
    Inventory state{methods, *context, push, {}, {}, colors, depth, layout, flips};
    state.unsupported_private_state = state.pending_work = state.unknown_reference = false;
    state.observed_backend = Backend::absent;
    FrozenBoundary frozen{Phase::ready, 7, true, true, Backend::absent};
    std::vector<uint32_t> a{0x12345678}, b;
    std::string error;
    check(project(state, frozen, a, error), "ready projection succeeds");
    check(error.empty(), "success clears error");
    check(project(state, frozen, b, error) && a == b, "repeat capture is stable");
    check(methods.latch == 0 && methods.transform_constants[511][3] == 0 &&
          context->iomap_table.ea[4095] == UINT32_MAX && flips.empty(), "native input unchanged");
    methods.transform_constants[511][3] = 0x7fa12345; // signalling-NaN payload bits
    check(project(state, frozen, b, error) && a != b, "raw shader bits affect projection");
    check(std::find(b.begin(), b.end(), 0x7fa12345) != b.end(), "shader NaN payload copied without float conversion");
    a = b;
    methods.transform_constants[511][3] ^= 1;
    check(project(state, frozen, b, error) && a != b, "one constant bit changes projection");
    flips = {3, 1, 7};
    check(project(state, frozen, a, error), "flip queue projects");
    flips = {1, 3, 7};
    check(project(state, frozen, b, error) && a != b, "queue ordering retained");
    const auto queue_before = flips;
    check(project(state, frozen, a, error) && flips == queue_before, "queue capture never pops");
    state.initialized = true;
    state.observed_backend = Backend::null_software;
    state.report_presence = Presence::present;
    state.reports = empty_reports;
    state.rsx_ack = state.rsx_lock = true;
    frozen.phase = Phase::initialized;
    frozen.backend = Backend::guest_memory_coherent;
    check(project(state, frozen, b, error) && a != b, "initialized empty distinct from ready");
    const auto good = b;
    auto rejects = [&](const char* why) {
        b = good;
        check(!project(state, frozen, b, error) && !error.empty() && b == good, why);
    };
    state.rsx_ack = false; rejects("missing native RSX ack fails atomically"); state.rsx_ack = true;
    state.rsx_lock = false; rejects("missing native pause lock fails"); state.rsx_lock = true;
    state.pending_work = true; rejects("pending worker fails"); state.pending_work = false;
    state.unknown_reference = true; rejects("unknown object reference fails"); state.unknown_reference = false;
    state.unsupported_private_state = true; rejects("private GPU state fails"); state.unsupported_private_state = false;
    state.observed_backend = Backend::unknown; rejects("unknown observed backend fails despite caller coherent assertion");
    state.observed_backend = Backend::null_software;
    frozen.all_writers_excluded = false; rejects("writer exclusion required"); frozen.all_writers_excluded = true;
    frozen.workers_acknowledged = false; rejects("worker acknowledgement required"); frozen.workers_acknowledged = true;
    context->display_buffers_count = 9; rejects("invalid native buffer count fails"); context->display_buffers_count = 0;
    frozen.generation++;
    check(project(state, frozen, b, error) && b == good, "generation is metadata, not guest state");
    frozen.backend = Backend::unknown;
    check(project(state, frozen, b, error) && b == good, "actual Null backing succeeds with unknown caller hint");
    state.fifo.presence = Presence::present;
    state.fifo.command = 0x40000000;
    state.fifo.remaining = 2;
    check(project(state, frozen, a, error) && a != b, "FIFO present distinct from absent");
    state.fifo.remaining++;
    check(project(state, frozen, b, error) && a != b, "FIFO remaining count matters");
    state.restore_command++;
    check(project(state, frozen, a, error) && a != b, "restore command matters");
    methods.register_vertex_info[15].data[3] = 0x80000000;
    check(project(state, frozen, b, error) && a != b, "immediate vertex sign bits retained");
    push[0].data.push_back(0xff800001);
    push[0].dword_count = 1;
    check(project(state, frozen, a, error) && a != b, "vertex push data retained");
    const auto raw = push[0].data[0];
    check(project(state, frozen, b, error) && b == a && push[0].data[0] == raw,
          "push buffer read is const");
    auto changes = [&](const char* message, auto mutate, auto restore) {
        check(project(state, frozen, a, error), "baseline before field perturbation");
        mutate();
        check(project(state, frozen, b, error) && a != b, message);
        restore();
        check(project(state, frozen, b, error) && a == b, "restoring one field restores projection");
    };
    changes("upper forward IO map observed", [&] { context->iomap_table.ea[4095] = 0x12300000; },
        [&] { context->iomap_table.ea[4095] = UINT32_MAX; });
    changes("upper reverse IO map observed", [&] { context->iomap_table.io[4095] = 0x23400000; },
        [&] { context->iomap_table.io[4095] = UINT32_MAX; });
    changes("vblank high bits observed", [&] { state.vblank_count = 1ull << 63; },
        [&] { state.vblank_count = 0; });
    changes("pending event high bits observed", [&] { context->unsent_gcm_events = 1ull << 40; },
        [&] { context->unsent_gcm_events = 0; });
    changes("guest callback address observed", [&] { state.flip_handler = 0x12345678; },
        [&] { state.flip_handler = 0; });
    changes("framebuffer layout observed", [&] { layout.color_addresses[3] = 0xc0000100; },
        [&] { layout.color_addresses[3] = 0; });
    // Before bind, fields other than bound have no defined native values. They
    // must not accidentally leak into ready/absent records.
    changes("tile bound presence observed", [&] {
        context->tiles[0] = GcmTileInfo{0, 0x10000, 0x20000, 256, 3, 4, 5, true};
    }, [&] { context->tiles[0].bound = false; });
    changes("zcull bound presence observed", [&] {
        context->zculls[0] = GcmZcullInfo{0x1000, 16, 32, 64, 1, 2, 3, 4, 5, 6, 7, true};
    }, [&] { context->zculls[0].bound = false; });
    std::array<::rsx::draw_range_t, 2> ranges{{{0, 1, 3}, {7, 2, 4}}};
    std::array<::rsx::barrier_t, 2> barriers{};
    barriers[0].draw_id = 0;
    barriers[0].timestamp = 1ull << 40;
    barriers[0].address = 0x20000;
    barriers[0].type = ::rsx::transform_constant_update_barrier;
    barriers[1] = barriers[0]; barriers[1].draw_id = 1;
    state.draw.ranges = ranges; state.draw.barriers = barriers;
    changes("draw range order observed", [&] { std::swap(ranges[0], ranges[1]); },
        [&] { std::swap(ranges[0], ranges[1]); });
    changes("draw barrier order observed", [&] { std::swap(barriers[0], barriers[1]); },
        [&] { std::swap(barriers[0], barriers[1]); });
    changes("draw barrier sequence high bits observed", [&] { barriers[0].timestamp ^= 1ull << 60; },
        [&] { barriers[0].timestamp ^= 1ull << 60; });
    changes("draw iterator logical index observed", [&] { state.draw.range_index = 1; },
        [&] { state.draw.range_index = 0; });
    changes("surface field observed", [&] { colors[0].pitch = 256; },
        [&] { colors[0].pitch = 0; });
    state.draw.rendering = true; rejects("active draw rejected"); state.draw.rendering = false;
    state.queued_in_progress = true; rejects("in-progress flip rejected"); state.queued_in_progress = false;
    state.fifo.presence = static_cast<Presence>(99); rejects("unknown FIFO presence rejected"); state.fifo.presence = Presence::present;
    frozen.phase = static_cast<Phase>(99); rejects("unknown lifecycle rejected"); frozen.phase = Phase::initialized;

    using namespace ::rsx::reports;
    std::array<occlusion_query_info, 2048> queries{};
    std::array<query_stat_counter, 8192> statistics{};
    std::vector<occlusion_query_info*> free;
    for (size_t i = queries.size(); i; --i) free.push_back(&queries[i - 1]);
    ReportInventory reports;
    reports.kind = ControllerKind::software;
    reports.queries = queries; reports.statistics = statistics; reports.free_queries = free;
    ReportProjection r1, r2;
    check(project_reports(reports, r1, report_error) && r1.words == empty_reports.words,
          "typed empty inventory matches actual native constructor/accessor exactly");
    statistics[8191].result = 0x80000001;
    check(project_reports(reports, r2, report_error) && r1.words != r2.words,
          "software statistics raw result/sign bits affect capture");
    statistics[8191].result = 0;
    std::swap(free[0], free[1]);
    check(project_reports(reports, r2, report_error) && r1.words != r2.words,
          "free query allocation order affects projection without host addresses");
    std::swap(free[0], free[1]);
    auto report_rejects = [&](const char* message) {
        const auto before = r2.words;
        const auto count_before = r2.pending_count;
        check(!project_reports(reports, r2, report_error) && !report_error.empty() &&
              r2.words == before && r2.pending_count == count_before, message);
    };
    queries[2047].driver_handle = 7;
    report_rejects("GPU handle rejected without driver query"); queries[2047].driver_handle = 0;
    queries[2047].pending = true; queries[2047].num_draws = 1;
    report_rejects("unknown pending result rejected instead of initialized-zero witness");
    queries[2047] = {};
    occlusion_query_info foreign{};
    free[0] = &foreign; report_rejects("foreign query pointer rejected"); free[0] = &queries[2047];
    free[0] = free[1]; report_rejects("duplicate free query rejected"); free[0] = &queries[2047];
    // Two software reports whose zero-draw queries have known native memory
    // results. References are normalized to pool/report ordinals, not pointers.
    free.erase(free.begin(), free.begin() + 2); reports.free_queries = free;
    queries[2047].pending = queries[2046].pending = true;
    std::array<queued_report_write, 2> writes{};
    writes[0].query = &queries[2047]; writes[0].forwarder = &writes[1];
    writes[0].sink = vm::addr_t{0x10000}; writes[0].sync_tag = 0x100000002ull;
    writes[1].query = &queries[2046]; writes[1].sink = vm::addr_t{0x20000};
    writes[1].sink_alias = {vm::addr_t{0x30000}, vm::addr_t{0x40000}};
    reports.writes = writes;
    check(project_reports(reports, r1, report_error) && r1.pending_count == 2,
          "ordered known software report queue projects");
    writes[0].sink = vm::addr_t{0x10010};
    check(project_reports(reports, r2, report_error) && r1.words != r2.words,
          "report guest sink affects projection"); writes[0].sink = vm::addr_t{0x10000};
    std::swap(writes[1].sink_alias[0], writes[1].sink_alias[1]);
    check(project_reports(reports, r2, report_error) && r1.words != r2.words,
          "report alias ordering retained");
    std::swap(writes[1].sink_alias[0], writes[1].sink_alias[1]);
    writes[0].forwarder = &writes[0]; report_rejects("report forwarder cycle rejected"); writes[0].forwarder = &writes[1];
    queued_report_write foreign_write{};
    writes[0].forwarder = &foreign_write; report_rejects("foreign report reference rejected"); writes[0].forwarder = &writes[1];
    reports.timed_pending = true; report_rejects("unprojected host-clock pending work rejected"); reports.timed_pending = false;
    reports.pages[0] = {{0x2000, 3, 0}, {0x1000, 3, 0}};
    check(project_reports(reports, r1, report_error), "software page metadata projects");
    std::swap(reports.pages[0][0], reports.pages[0][1]);
    check(project_reports(reports, r2, report_error) && r1.words == r2.words,
          "unordered page maps canonicalized by guest address");
    const auto queries_before = queries[2047].pending;
    const auto source_before = writes[0].query;
    check(project_reports(reports, r2, report_error) && queries[2047].pending == queries_before &&
          writes[0].query == source_before && writes[0].forwarder == &writes[1],
          "pure report capture never retires/removes/rewrites native queue or query");
    std::array<occlusion_query_info, 2048> relocated_queries = queries;
    auto relocated_writes = writes;
    relocated_writes[0].query = &relocated_queries[2047];
    relocated_writes[1].query = &relocated_queries[2046];
    relocated_writes[0].forwarder = &relocated_writes[1];
    auto relocated_free = free;
    for (size_t i = 0; i < relocated_free.size(); ++i)
        relocated_free[i] = &relocated_queries[2045 - i];
    ReportInventory relocated = reports;
    relocated.queries = relocated_queries; relocated.writes = relocated_writes; relocated.free_queries = relocated_free;
    check(project_reports(relocated, r1, report_error) && r1.words == r2.words,
          "relocated nonempty native query/report pools preserve canonical bytes");
    state.reports = r1; state.async_pending = r1.pending_count;
    check(project(state, frozen, a, error), "known software pending report count is explained by controller projection");
    state.async_pending++;
    rejects("unexplained async pending work rejected"); state.async_pending--;
    std::cout << "rpcs3_device_native: " << checks << " checks passed\n";
}
