// SPDX-License-Identifier: GPL-2.0-or-later
#include "stdafx.h"
#include "emucap_rpcs3_spu_device.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/Cell/lv2/sys_spu.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/lv2/sys_interrupt.h"
#include "util/vm.hpp"
#include <algorithm>

namespace emucap_rpcs3::spu_device {
Channel observe_channel(const spu_channel& c) { return {c.data.load(), c.jostling_value.load()}; }
Mailbox observe_mailbox(const spu_channel_4_t& c) {
    const auto v = c.values.load();
    return {v.waiting, v.count, v.value3_inval, {v.value0, v.value1, v.value2, c.value3.load()}, c.jostling_value.load()};
}
Command observe_command(const spu_mfc_cmd& c) { return {c.cmd, c.tag, c.size, c.lsa, c.eal, c.eah}; }
namespace {
bool fail(std::string& error, const char* why) { error = why; return false; }
bool command_known(uint32_t cmd) {
    switch (cmd) {
    case MFC_PUT_CMD: case MFC_PUTB_CMD: case MFC_PUTF_CMD:
    case MFC_PUTS_CMD: case MFC_PUTBS_CMD: case MFC_PUTFS_CMD:
    case MFC_PUTR_CMD: case MFC_PUTRB_CMD: case MFC_PUTRF_CMD:
    case MFC_GET_CMD: case MFC_GETB_CMD: case MFC_GETF_CMD:
    case MFC_GETS_CMD: case MFC_GETBS_CMD: case MFC_GETFS_CMD:
    case MFC_PUTL_CMD: case MFC_PUTLB_CMD: case MFC_PUTLF_CMD:
    case MFC_PUTRL_CMD: case MFC_PUTRLB_CMD: case MFC_PUTRLF_CMD:
    case MFC_GETL_CMD: case MFC_GETLB_CMD: case MFC_GETLF_CMD:
    case MFC_GETLLAR_CMD: case MFC_PUTLLC_CMD: case MFC_PUTLLUC_CMD: case MFC_PUTQLLUC_CMD:
    case MFC_SNDSIG_CMD: case MFC_SNDSIGB_CMD: case MFC_SNDSIGF_CMD:
    case MFC_BARRIER_CMD: case MFC_EIEIO_CMD: case MFC_SYNC_CMD:
    case MFC_SDCRT_CMD: case MFC_SDCRTST_CMD: case MFC_SDCRZ_CMD: case MFC_SDCRS_CMD: case MFC_SDCRF_CMD:
        return true;
    default: return false;
    }
}
bool list_command(uint32_t cmd) {
    switch (cmd) {
    case MFC_PUTL_CMD: case MFC_PUTLB_CMD: case MFC_PUTLF_CMD:
    case MFC_PUTRL_CMD: case MFC_PUTRLB_CMD: case MFC_PUTRLF_CMD:
    case MFC_GETL_CMD: case MFC_GETLB_CMD: case MFC_GETLF_CMD: return true;
    default: return false;
    }
}
struct Writer {
    std::vector<uint32_t> words;
    void word(uint32_t v) { words.push_back(v); }
    void wide(uint64_t v) { word(static_cast<uint32_t>(v)); word(static_cast<uint32_t>(v >> 32)); }
    void presence(Presence v) { word(static_cast<uint32_t>(v)); }
    size_t section(uint32_t tag, Presence p) { word(tag); presence(p); word(0); return words.size(); }
    void end(size_t at) { words[at - 1] = static_cast<uint32_t>(words.size() - at); }
    void command(const Command& c) { word(c.command); word(c.tag); word(c.size); word(c.lsa); word(c.eal); word(c.eah); }
    void bytes(const std::array<std::byte, 128>& data) {
        word(128);
        for (size_t i = 0; i < data.size(); i += 4) {
            uint32_t value = 0;
            for (unsigned j = 0; j < 4; ++j) value |= std::to_integer<uint32_t>(data[i + j]) << (8 * j);
            word(value);
        }
    }
};
}

bool References::add(ReferenceKind kind, const void* pointer, uint32_t id, std::string& error) {
    if (!pointer || !id) return fail(error, "SPU: reference lacks pinned identity");
    for (const auto& entry : entries_)
        if (entry.kind == kind && (entry.pointer == pointer || entry.id == id))
            return fail(error, "SPU: duplicate reference pointer or guest identity");
    entries_.push_back({kind, pointer, id}); error.clear(); return true;
}
bool References::add_group(const lv2_spu_group& g, std::string& error) { return add(ReferenceKind::group, &g, g.id, error); }
bool References::add_event_queue(const lv2_event_queue& q, std::string& error) { return add(ReferenceKind::event_queue, &q, q.id, error); }
bool References::add_interrupt_tag(const lv2_int_tag& t, std::string& error) { return add(ReferenceKind::interrupt_tag, &t, t.id, error); }
bool References::resolve(ReferenceKind kind, const void* pointer, uint32_t& id, std::string& error) const {
    if (!pointer) { id = 0; error.clear(); return true; }
    for (const auto& entry : entries_) if (entry.kind == kind && entry.pointer == pointer) {
        id = entry.id; error.clear(); return true;
    }
    return fail(error, "SPU: unresolved group/event-queue/interrupt-tag reference");
}

bool project(const Inventory& s, const FrozenBoundary& b, State& output, std::string& error) {
    if (!b.all_writers_excluded || !b.workers_acknowledged || !b.instruction_boundary)
        return fail(error, "SPU: shared writer exclusion, worker acknowledgements and instruction boundary required");
    if ((b.phase != Phase::constructed && b.phase != Phase::initialized) ||
        s.initialized != (b.phase == Phase::initialized))
        return fail(error, "SPU: unknown or mismatched initialization phase");
    if (!s.id || (s.kind != Kind::threaded && s.kind != Kind::raw && s.kind != Kind::isolated) ||
        ((s.kind == Kind::threaded) != (s.group_id != 0)))
        return fail(error, "SPU: invalid thread kind/identity/group relation");
    if (s.unsafe_continuation || s.unknown_dma || s.range_lock != Presence::empty)
        return fail(error, "SPU: private/unpublished DMA, host continuation or unknown range-lock backing");
    if (s.timed_dma && !s.dma.empty()) return fail(error, "SPU: timed/shuffled DMA continuation has no logical clock projection");
    if (s.local_store != Presence::uninitialized && s.local_store != Presence::present)
        return fail(error, "SPU: unknown local storage presence");
    if (s.initialized && s.local_store != Presence::present)
        return fail(error, "SPU: initialized local storage backing is unknown");
    if (s.mailbox.count > 4 || (s.mailbox.pending & spu_channel_4_t::jostling_flag) ||
        s.dma.size() > 16 || (s.proxy_writes & ~0x1fu))
        return fail(error, "SPU: invalid mailbox/MFC queue or unpublished mailbox handoff");
    if (s.initialized && ((s.events >> 16) & 0xff))
        return fail(error, "SPU: event writer still holds channel lock");
    for (const auto& c : s.dma) {
        if (!command_known(c.command) || c.tag > 0xff || (c.tag & ~0x9fu) || c.size > 0xffff)
            return fail(error, "SPU: unknown queued MFC command/continuation format");
        const bool list = list_command(c.command);
        if (c.eah || (!list && c.eal >= 0xc0000000u) || (list && (c.eal >= SPU_LS_SIZE || (c.size & 7))))
            return fail(error, "SPU: DMA effective address/private GPU-MMIO or list backing is unsupported");
    }
    if (s.last_exit_presence != Presence::uninitialized && s.last_exit_presence != Presence::present)
        return fail(error, "SPU: unknown exit-status presence");
    if (s.reservation_address && (!s.reservation_backing_present ||
        s.reservation_backing.guest_address != s.reservation_address || (s.reservation_address & 127)))
        return fail(error, "SPU: active reservation lacks a complete matching frozen backing/stamp view");
    Writer w;
    w.word(0x53505544); w.word(1); w.word(s.id); w.word(static_cast<uint32_t>(s.kind)); w.word(static_cast<uint32_t>(b.phase));
    auto at = w.section(1, s.local_store);
    w.word(s.index); w.word(s.lv2_id); w.word(s.option); w.word(s.group_id); w.word(s.guest_ls); w.presence(s.range_lock);
    w.end(at);
    at = w.section(2, Presence::present);
    w.word(static_cast<uint32_t>(s.channels.size()));
    for (const auto& c : s.channels) { w.wide(c.data); w.wide(c.pending); }
    w.wide(s.snr_config); w.word(s.tag_update); w.word(s.tag_mask); w.word(s.stall_mask);
    w.end(at);
    at = w.section(3, s.mailbox.count ? Presence::present : Presence::empty);
    w.word(s.mailbox.waiting); w.word(s.mailbox.count); w.word(s.mailbox.invalidation);
    for (auto value : s.mailbox.values) w.word(value);
    w.wide(s.mailbox.pending); w.end(at);
    at = w.section(4, s.dma.empty() ? Presence::empty : Presence::present);
    w.command(s.current); w.command(s.proxy); w.word(s.proxy_writes); w.word(s.proxy_mask);
    w.word(s.barrier); w.word(s.fence); w.word(static_cast<uint32_t>(s.dma.size()));
    for (const auto& c : s.dma) w.command(c);
    w.end(at);
    at = w.section(5, s.initialized ? Presence::present : Presence::uninitialized);
    if (s.initialized) w.wide(s.events); // Native ch_events has no constructor initializer.
    w.wide(s.decrementer_start); w.word(s.decrementer_value); w.word(s.decrementer_frozen); w.word(s.interrupts_enabled);
    w.word(s.run_control); w.word(s.status); w.word(s.npc); w.word(s.allow_work_interrupts); w.word(s.work_iteration);
    w.word(s.stop_protection); w.presence(s.last_exit_presence);
    if (s.last_exit_presence == Presence::present) w.word(s.last_exit_value);
    w.end(at);
    at = w.section(6, Presence::present);
    w.word(static_cast<uint32_t>(s.queues.size()));
    for (const auto& q : s.queues) { w.word(q[0]); w.word(q[1]); }
    w.word(static_cast<uint32_t>(s.ports.size())); for (auto id : s.ports) w.word(id);
    w.word(static_cast<uint32_t>(s.interrupts.size()));
    for (const auto& i : s.interrupts) { w.wide(i.mask); w.wide(i.status); w.word(i.tag); }
    w.end(at);
    at = w.section(7, s.reservation_address ? Presence::present : Presence::absent);
    if (s.reservation_address) {
        w.word(s.reservation_address); w.wide(s.reservation_time); w.bytes(s.reservation_data);
        w.word(s.reservation_backing.guest_address); w.wide(s.reservation_backing.stamp); w.bytes(s.reservation_backing.bytes);
    }
    w.end(at);
    if (w.words.size() > 4096) return fail(error, "SPU: bounded projection exceeded 4096 words");
    State result{s.id, std::move(w.words)}; output = std::move(result); error.clear(); return true;
}
}

#ifndef EMUCAP_SPU_DEVICE_COMPONENT_TEST
namespace vm { extern atomic_t<u64, 128> g_range_lock_set[64]; }

bool spu_thread::emucap_capture_device(const emucap_rpcs3::spu_device::FrozenBoundary& b,
    const emucap_rpcs3::spu_device::References& refs,
    const emucap_rpcs3::spu_device::ReservationReader& reader,
    emucap_rpcs3::spu_device::State& output, std::string& error) const
{
    using namespace emucap_rpcs3::spu_device;
    if (!b.all_writers_excluded || !b.workers_acknowledged || !b.instruction_boundary) {
        error = "SPU: caller must retain every writer/worker exclusion at an instruction boundary"; return false;
    }
    Inventory s;
    s.id = id; s.index = index; s.lv2_id = lv2_id; s.option = option; s.kind = static_cast<Kind>(thread_type);
    if (!refs.resolve(ReferenceKind::group, group, s.group_id, error)) return false;
    const auto status = status_npc.load(); // Explicitly value initialized natively.
    if (thread_type == spu_type::threaded) {
        if (!group) { error = "SPU: threaded object has no group"; return false; }
        const auto group_state = group->run_state.load();
        const bool ran = group->stop_count.load() != 0 || status.status != 0;
        const bool fresh = !ran && (group_state == SPU_THREAD_GROUP_STATUS_NOT_INITIALIZED || group_state == SPU_THREAD_GROUP_STATUS_INITIALIZED);
        if (!ran && !fresh) { error = "SPU: native group cannot prove channel initialization phase"; return false; }
        s.initialized = ran;
    } else if (thread_type == spu_type::raw || thread_type == spu_type::isolated) {
        if (group || index >= 5) { error = "SPU: unknown raw/isolated context"; return false; }
        s.initialized = true; // Ordinary native raw/isolated constructor calls cpu_init().
    } else { error = "SPU: unknown native type"; return false; }
    if (s.initialized != (b.phase == Phase::initialized)) { error = "SPU: caller/native lifecycle mismatch"; return false; }
    if (!shm || !ls || shm->size() != SPU_LS_SIZE) { error = "SPU: native local storage backing unknown"; return false; }
    s.local_store = s.initialized ? Presence::present : Presence::uninitialized;
    s.guest_ls = vm_offset(); // Guest address, not native ls/shm pointers.
    bool known_range = false;
    for (const auto& entry : vm::g_range_lock_set) if (&entry == range_lock) {
        known_range = true; s.range_lock = entry.load() ? Presence::present : Presence::empty; break;
    }
    if (!known_range) { error = "SPU: unresolved native DMA range-lock reference"; return false; }
    s.unsafe_continuation = unsavable || in_cpu_work || current_func != nullptr;
#if defined(ARCH_X64)
    s.unsafe_continuation |= hv_ctx.x86.rsp != 0;
#else
    s.unsafe_continuation |= std::any_of(std::begin(hv_ctx.regs), std::end(hv_ctx.regs), [](u64 value) { return value != 0; });
#endif
    const spu_channel* channels[] = {&ch_tag_stat, &ch_stall_stat, &ch_atomic_stat, &ch_out_mbox,
        &ch_out_intr_mbox, &ch_snr1, &ch_snr2, &exit_status};
    for (size_t i = 0; i < s.channels.size(); ++i) s.channels[i] = observe_channel(*channels[i]);
    s.mailbox = observe_mailbox(ch_in_mbox);
    s.current = observe_command(ch_mfc_cmd); s.proxy = observe_command(mfc_prxy_cmd);
    if (mfc_size > std::size(mfc_queue)) { error = "SPU: native MFC queue exceeds sixteen entries"; return false; }
    for (u32 i = 0; i < mfc_size; ++i) s.dma.push_back(observe_command(mfc_queue[i]));
    s.timed_dma = mfc_last_timestamp != 0;
    s.barrier = mfc_barrier; s.fence = mfc_fence; s.proxy_mask = mfc_prxy_mask.load(); s.proxy_writes = mfc_prxy_write_state.all;
    s.tag_update = ch_tag_upd; s.tag_mask = ch_tag_mask; s.stall_mask = ch_stall_mask; s.snr_config = snr_config;
    if (s.initialized) s.events = ch_events.load().all;
    s.decrementer_start = ch_dec_start_timestamp; s.decrementer_value = ch_dec_value; s.decrementer_frozen = is_dec_frozen;
    s.interrupts_enabled = interrupts_enabled; s.run_control = run_ctrl.load(); s.status = status.status; s.npc = status.npc;
    s.allow_work_interrupts = allow_interrupts_in_cpu_work; s.work_iteration = cpu_work_iteration_count;
    s.stop_protection = stop_flag_removal_protection;
    if ((status.status >> 16) == SYS_SPU_THREAD_STOP_THREAD_EXIT) {
        s.last_exit_presence = Presence::present; s.last_exit_value = last_exit_status.load();
    }
    for (size_t i = 0; i < s.queues.size(); ++i) {
        s.queues[i][0] = spuq[i].first;
        if (!refs.resolve(ReferenceKind::event_queue, spuq[i].second.get(), s.queues[i][1], error)) return false;
    }
    for (size_t i = 0; i < s.ports.size(); ++i)
        if (!refs.resolve(ReferenceKind::event_queue, spup[i].get(), s.ports[i], error)) return false;
    for (size_t i = 0; i < s.interrupts.size(); ++i) {
        s.interrupts[i].mask = int_ctrl[i].mask.load(); s.interrupts[i].status = int_ctrl[i].stat.load();
        if (!refs.resolve(ReferenceKind::interrupt_tag, int_ctrl[i].tag.get(), s.interrupts[i].tag, error)) return false;
    }
    s.reservation_address = raddr;
    if (raddr) {
        s.reservation_time = rtime;
        std::copy(std::begin(rdata), std::end(rdata), s.reservation_data.begin());
        if (!reader || !reader(raddr, s.reservation_backing, error)) {
            if (error.empty()) error = "SPU: reservation backing/stamp has no complete existing read view";
            return false;
        }
        s.reservation_backing_present = true;
    }
    return project(s, b, output, error);
}

bool emucap_rpcs3::spu_device::capture(const spu_thread& spu, const FrozenBoundary& b,
    const References& refs, const ReservationReader& reader, State& output, std::string& error)
{
    return spu.emucap_capture_device(b, refs, reader, output, error);
}
#endif
