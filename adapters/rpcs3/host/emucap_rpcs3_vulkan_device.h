// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <vulkan/vulkan_core.h>
#include <array>
#include <condition_variable>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

class VKGSRender;
namespace emucap_rpcs3::vulkan_device {
struct NativeAccess;
enum class Scope : uint32_t { explicit_resources = 1, native_renderer = 2 };
enum class Kind : uint32_t { color = 1, depth = 2, texture = 3, dma = 4, host_labels = 5, conditional = 6 };
struct Key {
    Kind kind = Kind::texture;
    uint32_t guest_address = 0, ordinal = 0;
    auto operator<=>(const Key&) const = default;
};
struct Descriptor {
    Key key;
    uint64_t guest_extent = 0;
    uint32_t format = 0, guest_format = 0, width = 0, height = 0, depth = 1;
    uint32_t mip_levels = 1, layers = 1, samples = 1, pitch = 0, raster = 0;
    uint32_t aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    std::array<uint32_t, 4> component_map{};
    std::vector<uint64_t> semantic;
    bool operator==(const Descriptor&) const = default;
};
// Handles/read views below are preparation-only resolver keys; none are copied
// into sealed output. Caller pins their lifetime through actual GPU completion.
struct Resource {
    Descriptor descriptor;
    VkImage image = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t queue_family = VK_QUEUE_FAMILY_IGNORED;
    uint64_t buffer_offset = 0, buffer_bytes = 0;
    const volatile std::byte* existing_host_view = nullptr;
    bool ready = false, lazy = false, spilled = false;
};
struct Edge {
    uint32_t role = 0, slot = 0;
    Key target;
    std::vector<uint64_t> semantic;
    bool operator==(const Edge&) const = default;
};
struct Device {
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice logical = VK_NULL_HANDLE;
    VkQueue graphics = VK_NULL_HANDLE;
    uint32_t graphics_family = 0;
};
struct Boundary {
    uint64_t generation = 0;
    bool all_writers_excluded = false;
    bool workers_acknowledged = false;
    bool owner_safe_point = false;
};
class Census {
    friend struct NativeAccess;
    friend Census explicit_census(Device, uint64_t, std::vector<Resource>, std::vector<Edge>);
    friend bool prepare(class Ticket&, const Census&, const Boundary&, std::string&);
    Scope scope_ = Scope::explicit_resources;
    const VKGSRender* native_owner_ = nullptr; // Preparation-only; never sealed/hashed.
    Device device_;
    uint64_t generation_ = 0;
    uint32_t covered_ = 0;
    std::vector<Resource> resources_;
    std::vector<Edge> edges_;
    std::vector<uint64_t> controls_;
    std::vector<std::string> issues_;
    std::array<uint64_t, 8> counts_{};
public:
    Scope scope() const { return scope_; }
    uint64_t generation() const { return generation_; }
    const auto& resources() const { return resources_; }
    const auto& edges() const { return edges_; }
    const auto& issues() const { return issues_; }
    const auto& counts() const { return counts_; }
};
// Explicit-scope producer for owned resources/tests. Cannot claim native census.
Census explicit_census(Device, uint64_t, std::vector<Resource>, std::vector<Edge> = {});
bool census(const VKGSRender&, const Boundary&, Census&, std::string&);

class Snapshot {
    friend bool prepare(class Ticket&, const Census&, const Boundary&, std::string&);
    friend bool capture(const Snapshot&, uint64_t, struct Output&, std::string&);
    struct Item { Descriptor descriptor; std::vector<std::byte> bytes; };
    uint64_t generation_ = 0;
    Scope scope_ = Scope::explicit_resources;
    std::vector<Item> resources_;
    std::vector<Edge> edges_;
    std::vector<uint64_t> controls_;
    Snapshot() = default;
public:
    uint64_t generation() const { return generation_; }
    Scope scope() const { return scope_; }
    size_t resource_count() const { return resources_.size(); }
};
enum class TicketState { requested, preparing, ready, failed, cancelled };
class Ticket {
    friend bool prepare(Ticket&, const Census&, const Boundary&, std::string&);
    friend bool prepare_owner(VKGSRender&, std::shared_ptr<Ticket>, const Boundary&, std::string&);
    const uint64_t generation_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    TicketState state_ = TicketState::requested;
    std::string error_;
    std::shared_ptr<const Snapshot> snapshot_;
public:
    explicit Ticket(uint64_t generation) : generation_(generation) {}
    uint64_t generation() const { return generation_; }
    TicketState state() const;
    void cancel(); // Wake requester immediately; owner retains resources until GPU completion.
    bool wait(std::shared_ptr<const Snapshot>&, std::string&); // No host deadline.
};
// Owner preparation only: actual submitted completion + sidecar-only transfers.
// No native flush/reset/poke, guest RAM write, FIFO/query consumption or clock advance.
bool prepare(Ticket&, const Census&, const Boundary&, std::string&);
bool prepare_owner(VKGSRender&, std::shared_ptr<Ticket>, const Boundary&, std::string&);
struct Output {
    Scope scope = Scope::explicit_resources;
    uint64_t digest = 0, resource_bytes = 0;
    std::vector<std::byte> canonical;
    bool operator==(const Output&) const = default;
};
// Pure and const: only sealed owned CPU bytes, no Vulkan/native calls. Failure atomic.
bool capture(const Snapshot&, uint64_t matching_generation, Output&, std::string&);
}
