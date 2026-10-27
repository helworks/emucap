// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_spu.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_interrupt.h"
#include "emucap_rpcs3_spu_device.h"
#include <cstdlib>
#include <iostream>
namespace logs { registerer::registerer(channel&) {} }
namespace utils { u64 _get_main_tid() { return 1; } }
namespace id_manager { thread_local u32 g_id = 0; }
namespace fmt {
[[noreturn]] void raw_verify_error(std::source_location, const char8_t*, usz) { std::abort(); }
[[noreturn]] void raw_range_error(std::source_location, usz, usz) { std::abort(); }
}
namespace d = emucap_rpcs3::spu_device;
namespace {
unsigned checks;
void check(bool value, const char* message) {
    ++checks;
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
}
int main() {
    // Actual native aggregate constructors/initializers, no fabricated thread.
    spu_channel channel;
    spu_channel_4_t mailbox{};
    spu_mfc_cmd command{};
    d::Inventory view;
    view.id = 0x02000001; view.group_id = 0x04000100;
    view.guest_ls = 0xe8040000;
    d::FrozenBoundary boundary{d::Phase::constructed, 17, true, true, true};
    std::string error;
    d::State a{0x1234, {0x5678}}, b;
    check(d::project(view, boundary, a, error), "constructed projection succeeds without reading uninitialized events");
    check(d::project(view, boundary, b, error) && a == b, "repeat capture stable");
    channel.data = spu_channel::bit_count | 0x80000001;
    channel.jostling_value = 0x7fa12345;
    const auto c = d::observe_channel(channel);
    check(c.data == channel.data.load() && c.pending == 0x7fa12345, "actual raw channel/pending bits retained");
    view.channels[3] = c;
    check(d::project(view, boundary, b, error) && a != b, "native channel perturbation changes projection");
    mailbox.values = spu_channel_4_t::sync_var_t{1, 4, 0x8001, 7, 8, 9};
    mailbox.value3 = 0x80000000; mailbox.jostling_value = 0x7fa12345;
    const auto m = d::observe_mailbox(mailbox);
    view.mailbox = m;
    check(d::project(view, boundary, a, error) && a != b, "native mailbox values/count/invalidation observed");
    check(d::observe_mailbox(mailbox) == m && d::observe_channel(channel) == c,
          "observation never pops/notifies/modifies actual native channels");
    command = {MFC_GETL_CMD, 0x83, 24, 0x100, 0x200, 0};
    view.dma = {d::observe_command(command)};
    check(d::project(view, boundary, b, error) && a != b, "stalled list DMA continuation observed");
    auto changes = [&](const char* why, auto mutate, auto restore) {
        check(d::project(view, boundary, a, error), "baseline before SPU field perturbation");
        mutate();
        check(d::project(view, boundary, b, error) && a != b, why);
        restore();
        check(d::project(view, boundary, b, error) && a == b, "restored field restores canonical SPU state");
    };
    changes("pending channel raw shader-like payload bits retained", [&] { view.channels[0].pending = 0x7fa12345; }, [&] { view.channels[0].pending = 0; });
    changes("channel high count/wait bits retained", [&] { view.channels[0].data = (1ull << 63) | (1ull << 32); }, [&] { view.channels[0].data = 0; });
    changes("mailbox FIFO order retained", [&] { std::swap(view.mailbox.values[0], view.mailbox.values[1]); }, [&] { std::swap(view.mailbox.values[0], view.mailbox.values[1]); });
    changes("mailbox invalidation sequence retained", [&] { view.mailbox.invalidation++; }, [&] { view.mailbox.invalidation--; });
    changes("DMA list next descriptor address retained", [&] { view.dma[0].eal += 8; }, [&] { view.dma[0].eal -= 8; });
    changes("DMA list remaining byte count retained", [&] { view.dma[0].size += 8; }, [&] { view.dma[0].size -= 8; });
    changes("DMA list next LS destination retained", [&] { view.dma[0].lsa += 16; }, [&] { view.dma[0].lsa -= 16; });
    changes("DMA stalled tag bit retained", [&] { view.dma[0].tag ^= 0x80; }, [&] { view.dma[0].tag ^= 0x80; });
    view.dma.push_back({MFC_GET_CMD, 7, 16, 0x1000, 0x20000, 0});
    changes("MFC queue order retained", [&] { std::swap(view.dma[0], view.dma[1]); }, [&] { std::swap(view.dma[0], view.dma[1]); });
    changes("MFC current command data retained", [&] { view.current.eah = 0x80000000; }, [&] { view.current.eah = 0; });
    changes("proxy partial write progress retained", [&] { view.proxy_writes = 0x15; }, [&] { view.proxy_writes = 0; });
    changes("proxy command full raw high EA bits retained", [&] { view.proxy.eah = 0xfedcba98; }, [&] { view.proxy.eah = 0; });
    changes("tag mask high bits retained", [&] { view.tag_mask = 0x80000001; }, [&] { view.tag_mask = 0; });
    changes("MFC barrier/fence bits retained", [&] { view.barrier = 0x80000000; view.fence = 0x40000000; }, [&] { view.barrier = view.fence = 0; });
    // Constructed ch_events is indeterminate natively; its typed section never
    // reads/encodes a fabricated event value. Initialized event bits are exact.
    check(d::project(view, boundary, a, error), "constructed event baseline");
    view.events = UINT64_MAX;
    check(d::project(view, boundary, b, error) && a == b, "constructed event presence omits uninitialized storage");
    view.events = 0;
    view.initialized = true; view.local_store = d::Presence::present; boundary.phase = d::Phase::initialized;
    check(d::project(view, boundary, b, error) && a != b, "initialized empty distinct from constructed");
    changes("event mask/status/count/wait bits retained", [&] { view.events = (0x80000001ull << 32) | (1ull << 31) | (1ull << 30) | SPU_EVENT_LR; }, [&] { view.events = 0; });
    changes("decrementer guest timebase bits retained without servicing", [&] { view.decrementer_start = 1ull << 60; view.decrementer_value = 0x80000001; }, [&] { view.decrementer_start = 0; view.decrementer_value = 0; });
    changes("raw next-PC/status distinct from architectural PC retained", [&] { view.npc = 0x12345; view.status = 0x80000001; }, [&] { view.npc = view.status = 0; });
    changes("interrupt mask/status/tag guest ID retained", [&] { view.interrupts[2] = {1ull << 60, 1ull << 59, 0x0a000001}; }, [&] { view.interrupts[2] = {}; });
    changes("SPU queue keys and guest bindings retained", [&] { view.queues[31] = {0xfedcba98, 0x8d000001}; view.ports[63] = 0x8d000001; }, [&] { view.queues[31] = {}; view.ports[63] = 0; });
    view.reservation_address = 0x20000;
    view.reservation_time = 0x1234567800000080ull;
    view.reservation_data[127] = std::byte{0x80};
    view.reservation_backing_present = true;
    view.reservation_backing.guest_address = view.reservation_address;
    view.reservation_backing.stamp = view.reservation_time ^ 128; // Already lost, but do not service LR.
    check(d::project(view, boundary, a, error), "stored reservation plus changed backing stamp captured without LR side effects");
    check(view.reservation_address == 0x20000 && view.events == 0, "reservation capture never clears raddr or latches LR event");
    changes("last reserved byte retained", [&] { view.reservation_data[127] ^= std::byte{1}; }, [&] { view.reservation_data[127] ^= std::byte{1}; });
    changes("last current reservation backing byte retained", [&] { view.reservation_backing.bytes[127] ^= std::byte{1}; }, [&] { view.reservation_backing.bytes[127] ^= std::byte{1}; });
    changes("current backing reservation stamp retained", [&] { view.reservation_backing.stamp ^= 128; }, [&] { view.reservation_backing.stamp ^= 128; });
    const auto good = a;
    auto rejects = [&](const char* why) {
        b = good;
        check(!d::project(view, boundary, b, error) && !error.empty() && b == good, why);
    };
    boundary.workers_acknowledged = false; rejects("unacknowledged DMA/event writer fails atomically"); boundary.workers_acknowledged = true;
    boundary.all_writers_excluded = false; rejects("missing every-writer exclusion fails"); boundary.all_writers_excluded = true;
    boundary.instruction_boundary = false; rejects("host/DMA stack continuation fails"); boundary.instruction_boundary = true;
    view.unsafe_continuation = true; rejects("private host continuation fails"); view.unsafe_continuation = false;
    view.unknown_dma = true; rejects("unknown DMA backing fails"); view.unknown_dma = false;
    view.range_lock = d::Presence::present; rejects("active native DMA range lock fails"); view.range_lock = d::Presence::empty;
    view.timed_dma = true; rejects("unprojected DMA timer fails"); view.timed_dma = false;
    view.events = 1ull << 16; rejects("active event channel writer fails"); view.events = 0;
    view.mailbox.count = 5; rejects("invalid native mailbox count fails"); view.mailbox.count = 4;
    view.mailbox.pending = spu_channel_4_t::jostling_flag; rejects("unpublished mailbox handoff fails"); view.mailbox.pending = m.pending;
    view.dma[1].command = 0xff; rejects("unknown active DMA command fails"); view.dma[1].command = MFC_GET_CMD;
    view.dma[1].eal = 0xc0000000; rejects("unprojected GPU-MMIO DMA fails"); view.dma[1].eal = 0x20000;
    view.dma[1].eah = 1; rejects("unresolved high DMA address fails"); view.dma[1].eah = 0;
    view.reservation_backing_present = false; rejects("unknown reservation backing fails without fake zeros"); view.reservation_backing_present = true;
    view.reservation_backing.guest_address++; rejects("mismatched backing guest identity fails"); view.reservation_backing.guest_address--;
    view.proxy_writes = 0x80; rejects("unknown proxy progress format fails"); view.proxy_writes = 0;
    view.dma.resize(17); rejects("oversized native MFC queue fails without truncation"); view.dma.resize(2);
    check(d::project(view, boundary, a, error), "valid state after rejected captures");
    boundary.generation++;
    check(d::project(view, boundary, b, error) && a == b, "freeze generation is metadata, not guest state");

    // Real native constructors for reference objects, never fabricated layouts.
    id_manager::g_id = 0x04000100;
    lv2_spu_group group("SPU device test", 1, 100, 0, nullptr, false, 0);
    id_manager::g_id = 0x8d000001;
    lv2_event_queue queue(1, 1, 8, 0, 0);
    id_manager::g_id = 0x0a000001;
    lv2_int_tag tag;
    d::References refs;
    check(refs.add_group(group, error) && refs.add_event_queue(queue, error) && refs.add_interrupt_tag(tag, error), "actual group/queue/tag references registered");
    uint32_t resolved = 7;
    check(refs.resolve(d::ReferenceKind::event_queue, &queue, resolved, error) && resolved == queue.id, "actual native queue resolved to guest ID");
    resolved = 7;
    check(!refs.resolve(d::ReferenceKind::interrupt_tag, &queue, resolved, error) && resolved == 7, "wrong typed reference fails atomically without dereference");
    check(!refs.resolve(d::ReferenceKind::event_queue, &channel, resolved, error) && resolved == 7, "unknown object reference fails without dereference");
    check(refs.resolve(d::ReferenceKind::event_queue, nullptr, resolved, error) && resolved == 0, "absent binding is explicit");
    check(!refs.add_event_queue(queue, error), "duplicate native reference rejected");
    std::cout << "rpcs3_spu_device_native: " << checks << " checks PASS\n";
}
