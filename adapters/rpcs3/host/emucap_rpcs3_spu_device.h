// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>
class spu_thread;
struct spu_channel;
struct spu_channel_4_t;
struct spu_mfc_cmd;
struct lv2_spu_group;
struct lv2_event_queue;
struct lv2_int_tag;

namespace emucap_rpcs3::spu_device {
enum class Phase : uint32_t { constructed = 1, initialized = 2 };
enum class Presence : uint32_t { uninitialized = 0, absent = 1, empty = 2, present = 3 };
enum class Kind : uint32_t { threaded = 0, raw = 1, isolated = 2 };
struct FrozenBoundary {
    Phase phase = Phase::constructed;
    uint64_t generation = 0; // Validation metadata, never hashed.
    bool all_writers_excluded = false;
    bool workers_acknowledged = false;
    bool instruction_boundary = false;
};
// Caller pins every CPU/group/IDM reference, LS and guest RAM and excludes ALL
// SPU, PPU/HLE MMIO, signal/event, reservation and DMA/RSX writers at the SAME
// CPU/RAM generation. A paused CPU flag alone is insufficient. This observer
// does not provide SPU scheduling, quiescence or a whole SPU/kernel certificate.
enum class ReferenceKind : uint32_t { group = 1, event_queue = 2, interrupt_tag = 3 };
class References {
    struct Entry { ReferenceKind kind; const void* pointer; uint32_t id; };
    std::vector<Entry> entries_;
    bool add(ReferenceKind, const void*, uint32_t, std::string&);
public:
    bool add_group(const lv2_spu_group&, std::string&);
    bool add_event_queue(const lv2_event_queue&, std::string&);
    bool add_interrupt_tag(const lv2_int_tag&, std::string&);
    bool resolve(ReferenceKind, const void*, uint32_t&, std::string&) const;
};
struct ReservationBacking {
    uint32_t guest_address = 0;
    uint64_t stamp = 0;
    std::array<std::byte, 128> bytes{};
};
// Read ONLY a complete existing frozen view and its actual reservation stamp.
// Never allocate/map, check/service a reservation, or manufacture zero content.
using ReservationReader = std::function<bool(uint32_t, ReservationBacking&, std::string&)>;
struct Channel { uint64_t data = 0, pending = 0; bool operator==(const Channel&) const = default; };
struct Mailbox {
    uint32_t waiting = 0, count = 0, invalidation = 0;
    std::array<uint32_t, 4> values{};
    uint64_t pending = 0;
    bool operator==(const Mailbox&) const = default;
};
struct Command { uint32_t command = 0, tag = 0, size = 0, lsa = 0, eal = 0, eah = 0; };
Channel observe_channel(const spu_channel&);
Mailbox observe_mailbox(const spu_channel_4_t&);
Command observe_command(const spu_mfc_cmd&);

// Typed normalized inventory, also used by isolated actual-native-type tests.
// Live capture derives this from a const native object, never caller assertions
// about arbitrary private work. No GPR/FPSCR/PC/SRR0 duplication (parent's 263).
struct Inventory {
    uint32_t id = 0, index = 0, lv2_id = 0, option = 0, group_id = 0, guest_ls = 0;
    Kind kind = Kind::threaded;
    bool initialized = false;
    Presence local_store = Presence::uninitialized, range_lock = Presence::empty;
    std::array<Channel, 8> channels{}; // tag, stall, atomic, out, out-intr, snr1, snr2, exit
    Mailbox mailbox;
    Command current, proxy;
    std::vector<Command> dma;
    uint32_t barrier = 0, fence = 0, proxy_mask = 0, proxy_writes = 0;
    uint32_t tag_update = 0, tag_mask = 0, stall_mask = 0;
    uint64_t snr_config = 0, events = 0, decrementer_start = 0;
    uint32_t decrementer_value = 0, run_control = 0, status = 0, npc = 0;
    bool interrupts_enabled = false, decrementer_frozen = false;
    bool allow_work_interrupts = false, stop_protection = false;
    uint32_t work_iteration = 0;
    Presence last_exit_presence = Presence::uninitialized;
    uint32_t last_exit_value = 0;
    std::array<std::array<uint32_t, 2>, 32> queues{}; // key, guest queue ID
    std::array<uint32_t, 64> ports{};
    struct Interrupt { uint64_t mask = 0, status = 0; uint32_t tag = 0; };
    std::array<Interrupt, 3> interrupts{};
    uint32_t reservation_address = 0;
    uint64_t reservation_time = 0;
    std::array<std::byte, 128> reservation_data{};
    bool reservation_backing_present = false;
    ReservationBacking reservation_backing;
    bool unsafe_continuation = false, unknown_dma = false, timed_dma = false;
};
struct State { uint32_t guest_id = 0; std::vector<uint32_t> words; bool operator==(const State&) const = default; };
// Schema 1: exact u32 fields and low/high u64 words in fixed tagged sections.
// Sequence order/length and typed presence retained. Encode words LE as bytes.
// Failure leaves output unchanged. Does not touch native architectural helpers.
bool project(const Inventory&, const FrozenBoundary&, State&, std::string&);
bool capture(const spu_thread&, const FrozenBoundary&, const References&,
             const ReservationReader&, State&, std::string&);
}
