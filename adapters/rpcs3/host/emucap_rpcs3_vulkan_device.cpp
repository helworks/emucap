// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef EMUCAP_VULKAN_SIDECAR_ONLY
#include "stdafx.h"
#include "Emu/RSX/VK/VKGSRender.h"
#include "Emu/RSX/VK/VKAsyncScheduler.h"
#include "Emu/RSX/VK/VKDMA.h"
#include "Emu/IdManager.h"
#include "Emu/RSX/Core/RSXContext.h"
#include <typeinfo>
#endif
#include "emucap_rpcs3_vulkan_device.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <thread>

namespace emucap_rpcs3::vulkan_device {
namespace {
constexpr uint32_t all_categories = 0xff;
constexpr uint64_t max_bytes = 256ull * 1024 * 1024;
constexpr size_t max_resources = 4096;
bool fail(std::string& error, const char* why) { error = why; return false; }
bool result(VkResult status, std::string& error, const char* call) {
    if (status == VK_SUCCESS) return true;
    error = std::string(call) + " failed: VkResult=" + std::to_string(status); return false;
}
uint32_t texel_bytes(uint32_t format) {
    switch (format) {
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R8G8_UNORM: case VK_FORMAT_R5G6B5_UNORM_PACK16:
    case VK_FORMAT_B5G6R5_UNORM_PACK16: case VK_FORMAT_D16_UNORM: return 2;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_B8G8R8A8_SRGB: return 4;
    default: return 0;
    }
}
struct Part { uint64_t offset, bytes; VkBufferImageCopy copy{}; };
struct Plan { const Resource* source; uint64_t bytes = 0; std::vector<Part> parts; };
bool plan(const Resource& r, uint64_t& offset, Plan& p, std::string& error) {
    const auto& d = r.descriptor;
    if (d.key.kind < Kind::color || d.key.kind > Kind::conditional)
        return fail(error, "NativeResource: unknown typed backing kind");
    if (!r.ready || r.lazy || r.spilled || d.samples != 1)
        return fail(error, "NativeResource: unready/lazy/spilled/MSAA backing unsupported");
    if (!d.guest_extent) return fail(error, "NativeResource: full guest extent is unknown");
    p.source = &r;
    auto reserve = [&](uint64_t n, VkBufferImageCopy copy) {
        offset = (offset + 3) & ~3ull;
        if (!n || n > max_bytes || offset > max_bytes - n) return false;
        copy.bufferOffset = offset; p.parts.push_back({offset, n, copy}); offset += n; p.bytes += n; return true;
    };
    if (r.image) {
        const auto bpp = texel_bytes(d.format);
        if (!bpp || !d.width || !d.height || !d.depth || !d.mip_levels || d.mip_levels > 32 || !d.layers || d.layers > 2048 ||
            r.buffer || r.existing_host_view || r.layout == VK_IMAGE_LAYOUT_UNDEFINED || r.layout == VK_IMAGE_LAYOUT_PREINITIALIZED)
            return fail(error, "NativeFormat: unknown full image format/extent/layout");
        const uint32_t expected_aspect = d.format == VK_FORMAT_D16_UNORM ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        if (d.aspect != expected_aspect) return fail(error, "NativeFormat: unsupported depth/stencil aspect conversion");
        uint32_t w = d.width, h = d.height, z = d.depth;
        for (uint32_t mip = 0; mip < d.mip_levels; ++mip) {
            uint64_t n = uint64_t(w) * h;
            if (n > max_bytes / bpp || z > max_bytes / (n * bpp) || d.layers > max_bytes / (n * bpp * z))
                return fail(error, "NativeResource: image extent exceeds bound");
            n *= uint64_t(z) * d.layers * bpp;
            VkBufferImageCopy copy{};
            copy.imageSubresource = {d.aspect, mip, 0, d.layers}; copy.imageExtent = {w, h, z};
            if (!reserve(n, copy)) return fail(error, "NativeResource: staging bound exceeded");
            w = std::max(1u, w / 2); h = std::max(1u, h / 2); z = std::max(1u, z / 2);
        }
    } else {
        if (!r.buffer_bytes || r.buffer_bytes > max_bytes || (r.buffer_bytes & 3) ||
            (!r.buffer && !r.existing_host_view) || (!r.existing_host_view && (r.buffer_offset & 3)))
            return fail(error, "NativeResource: unknown/unaligned full buffer extent");
        if (!reserve(r.buffer_bytes, {})) return fail(error, "NativeResource: staging bound exceeded");
    }
    return true;
}
struct Staging {
    VkDevice dev = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    void* mapping = nullptr;
    enum class Retirement { unproven, completed, device_lost };
    bool submitted = false;
    Retirement retirement = Retirement::unproven;
    void observe_retirement(VkResult status) {
        if (status == VK_SUCCESS) retirement = Retirement::completed;
        else if (status == VK_ERROR_DEVICE_LOST) retirement = Retirement::device_lost;
    }
    ~Staging() {
        // Memory/query errors do not prove the submission has retired. Keep
        // every object pinned, even after ticket failure/cancellation, until
        // actual fence success or the driver's terminal device-loss result.
        // Vulkan Lost Device rules make DEVICE_LOST equivalent to SUCCESS only
        // for resource in-use/pending lifetime; it never permits a snapshot.
        while (submitted && retirement == Retirement::unproven) {
            observe_retirement(vkGetFenceStatus(dev, fence));
            if (retirement == Retirement::unproven) std::this_thread::yield();
        }
        if (mapping) vkUnmapMemory(dev, memory);
        if (fence) vkDestroyFence(dev, fence, nullptr);
        if (pool) vkDestroyCommandPool(dev, pool, nullptr);
        if (buffer) vkDestroyBuffer(dev, buffer, nullptr);
        if (memory) vkFreeMemory(dev, memory, nullptr);
    }
};
void barrier(VkCommandBuffer cmd, const Resource& r, bool restore) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = restore ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = restore ? VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = restore ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : r.layout;
    b.newLayout = restore ? r.layout : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = r.image; b.subresourceRange = {r.descriptor.aspect, 0, r.descriptor.mip_levels, 0, r.descriptor.layers};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
}

Census explicit_census(Device device, uint64_t generation, std::vector<Resource> resources, std::vector<Edge> edges) {
    Census c; c.device_ = device; c.generation_ = generation; c.covered_ = all_categories;
    c.resources_ = std::move(resources); c.edges_ = std::move(edges); return c;
}
TicketState Ticket::state() const { std::lock_guard lock(mutex_); return state_; }
void Ticket::cancel() {
    { std::lock_guard lock(mutex_); if (state_ == TicketState::ready || state_ == TicketState::failed) return;
      state_ = TicketState::cancelled; error_ = "Vulkan preparation cancelled"; }
    changed_.notify_all();
}
bool Ticket::wait(std::shared_ptr<const Snapshot>& out, std::string& error) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return state_ == TicketState::ready || state_ == TicketState::failed || state_ == TicketState::cancelled; });
    if (state_ != TicketState::ready) { error = error_; return false; }
    out = snapshot_; error.clear(); return true;
}

bool prepare(Ticket& ticket, const Census& census, const Boundary& b, std::string& error) {
    {
        std::lock_guard lock(ticket.mutex_);
        if (ticket.state_ != TicketState::requested) return fail(error, "Vulkan preparation ticket already claimed/cancelled");
        ticket.state_ = TicketState::preparing;
    }
    auto finish = [&](bool success, std::shared_ptr<const Snapshot> snapshot = {}) {
        { std::lock_guard lock(ticket.mutex_);
          if (ticket.state_ == TicketState::cancelled) { error = ticket.error_; return false; }
          ticket.state_ = success ? TicketState::ready : TicketState::failed;
          ticket.error_ = error; ticket.snapshot_ = std::move(snapshot); }
        ticket.changed_.notify_all(); return success;
    };
    auto reject = [&](const char* why) { error = why; return finish(false); };
    if (!b.generation || b.generation != ticket.generation_ || b.generation != census.generation_ ||
        !b.all_writers_excluded || !b.workers_acknowledged || !b.owner_safe_point)
        return reject("Vulkan preparation requires matching generation and retained owner/writer exclusion");
    if (census.covered_ != all_categories) return reject("NativeCensusIncomplete");
    if (census.scope_ == Scope::native_renderer) {
#ifndef EMUCAP_VULKAN_SIDECAR_ONLY
        const auto* owner = census.native_owner_;
        if (!owner || !owner->is_current_thread() || !owner->external_interrupt_lock.load() || owner->external_interrupt_ack.load())
            return reject("NativeOwner: native preparation requires actual RSX owner before ack");
#else
        return reject("NativeOwner: native preparation unavailable in explicit sidecar-only build");
#endif
    }
    if (!census.issues_.empty()) { error = census.issues_.front(); return finish(false); }
    if (census.resources_.size() > max_resources || census.edges_.size() > 16384 || census.controls_.size() > 65536)
        return reject("NativeResource: bounded census exceeded");
    const auto& device = census.device_;
    if (!device.physical || !device.logical || !device.graphics) return reject("NativeDevice: missing live Vulkan context");
    auto resources = census.resources_;
    std::sort(resources.begin(), resources.end(), [](const auto& a, const auto& b) { return a.descriptor.key < b.descriptor.key; });
    std::vector<Plan> plans;
    uint64_t total = 0;
    for (size_t i = 0; i < resources.size(); ++i) {
        if (i && resources[i - 1].descriptor.key == resources[i].descriptor.key)
            return reject("NativeReference: duplicate logical resource identity");
        const auto& r = resources[i];
        if (r.descriptor.semantic.size() > 128)
            return reject("NativeResource: descriptor semantic bound exceeded");
        if (r.queue_family != VK_QUEUE_FAMILY_IGNORED && r.queue_family != device.graphics_family)
            return reject("NativeResource: external queue-family ownership unsupported");
        Plan p{};
        if (!plan(r, total, p, error)) return finish(false);
        plans.push_back(std::move(p));
    }
    auto edges = census.edges_;
    for (const auto& e : edges) {
        if (e.semantic.size() > 64) return reject("NativeReference: edge semantic bound exceeded");
        if (std::none_of(resources.begin(), resources.end(), [&](const auto& r) { return r.descriptor.key == e.target; }))
            return reject("NativeReference: unresolved resource edge");
    }
    std::sort(edges.begin(), edges.end(), [](const auto& a, const auto& b) {
        if (a.role != b.role) return a.role < b.role;
        if (a.slot != b.slot) return a.slot < b.slot;
        return a.target < b.target;
    });
    for (size_t i = 1; i < edges.size(); ++i)
        if (edges[i].role == edges[i-1].role && edges[i].slot == edges[i-1].slot)
            return reject("NativeReference: duplicate logical binding");
    // This waits ACTUAL submitted work on every queue, never recorded guest work.
    if (!result(vkDeviceWaitIdle(device.logical), error, "vkDeviceWaitIdle")) return finish(false);
    if (ticket.state() == TicketState::cancelled) return finish(false);
    auto snapshot = std::shared_ptr<Snapshot>(new Snapshot);
    snapshot->generation_ = b.generation; snapshot->scope_ = census.scope_; snapshot->edges_ = std::move(edges);
    snapshot->controls_ = census.controls_;
    if (!total) { error.clear(); return finish(true, std::move(snapshot)); }
    Staging stage; stage.dev = device.logical;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = total; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!result(vkCreateBuffer(device.logical, &bi, nullptr, &stage.buffer), error, "vkCreateBuffer")) return finish(false);
    VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(device.logical, stage.buffer, &req);
    VkPhysicalDeviceMemoryProperties mp{}; vkGetPhysicalDeviceMemoryProperties(device.physical, &mp);
    uint32_t memory_type = UINT32_MAX; bool coherent = false;
    for (unsigned pass = 0; pass < 2 && memory_type == UINT32_MAX; ++pass) for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        const auto flags = mp.memoryTypes[i].propertyFlags;
        if ((req.memoryTypeBits & (1u << i)) && (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) &&
            (pass || (flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))) { memory_type = i; coherent = flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; break; }
    }
    if (memory_type == UINT32_MAX) return reject("NativeResource: no host-visible staging memory");
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize = req.size; ai.memoryTypeIndex = memory_type;
    if (!result(vkAllocateMemory(device.logical, &ai, nullptr, &stage.memory), error, "vkAllocateMemory") ||
        !result(vkBindBufferMemory(device.logical, stage.buffer, stage.memory, 0), error, "vkBindBufferMemory")) return finish(false);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex = device.graphics_family;
    if (!result(vkCreateCommandPool(device.logical, &pi, nullptr, &stage.pool), error, "vkCreateCommandPool")) return finish(false);
    VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ci.commandPool = stage.pool; ci.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ci.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!result(vkAllocateCommandBuffers(device.logical, &ci, &cmd), error, "vkAllocateCommandBuffers")) return finish(false);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!result(vkBeginCommandBuffer(cmd, &begin), error, "vkBeginCommandBuffer")) return finish(false);
    VkMemoryBarrier readable{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    readable.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    readable.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &readable, 0, nullptr, 0, nullptr);
    for (const auto& p : plans) {
        const auto& r = *p.source;
        if (r.existing_host_view) continue;
        if (r.image) {
            barrier(cmd, r, false);
            for (const auto& part : p.parts) vkCmdCopyImageToBuffer(cmd, r.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stage.buffer, 1, &part.copy);
            barrier(cmd, r, true);
        } else {
            VkBufferCopy copy{r.buffer_offset, p.parts[0].offset, r.buffer_bytes};
            vkCmdCopyBuffer(cmd, r.buffer, stage.buffer, 1, &copy);
        }
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER}; host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
    if (!result(vkEndCommandBuffer(cmd), error, "vkEndCommandBuffer")) return finish(false);
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (!result(vkCreateFence(device.logical, &fi, nullptr, &stage.fence), error, "vkCreateFence")) return finish(false);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
    if (!result(vkQueueSubmit(device.graphics, 1, &submit, stage.fence), error, "vkQueueSubmit")) return finish(false);
    stage.submitted = true;
    for (;;) {
        const auto status = vkGetFenceStatus(device.logical, stage.fence);
        stage.observe_retirement(status);
        if (status == VK_NOT_READY) { std::this_thread::yield(); continue; }
        if (!result(status, error, "vkGetFenceStatus")) return finish(false);
        break;
    }
    if (ticket.state() == TicketState::cancelled) return finish(false);
    if (!result(vkMapMemory(device.logical, stage.memory, 0, VK_WHOLE_SIZE, 0, &stage.mapping), error, "vkMapMemory")) return finish(false);
    if (!coherent) {
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE}; range.memory = stage.memory; range.size = VK_WHOLE_SIZE;
        if (!result(vkInvalidateMappedMemoryRanges(device.logical, 1, &range), error, "vkInvalidateMappedMemoryRanges")) return finish(false);
    }
    for (const auto& p : plans) {
        Snapshot::Item item{p.source->descriptor, {}}; item.bytes.reserve(p.bytes);
        for (const auto& part : p.parts) {
            if (const auto* host = p.source->existing_host_view) {
                for (uint64_t i = 0; i < part.bytes; ++i) { const std::byte value = host[i]; item.bytes.push_back(value); }
            } else {
                const auto* bytes = static_cast<const std::byte*>(stage.mapping) + part.offset;
                item.bytes.insert(item.bytes.end(), bytes, bytes + part.bytes);
            }
        }
        snapshot->resources_.push_back(std::move(item));
    }
    error.clear(); return finish(true, std::move(snapshot));
}

bool capture(const Snapshot& snapshot, uint64_t generation, Output& output, std::string& error) {
    if (!generation || generation != snapshot.generation_) return fail(error, "Vulkan sealed snapshot generation mismatch");
    Output out; out.scope = snapshot.scope_; out.digest = 14695981039346656037ull;
    auto byte = [&](uint8_t v) { out.canonical.push_back(std::byte(v)); out.digest ^= v; out.digest *= 1099511628211ull; };
    auto word = [&](uint32_t v) { for (unsigned i = 0; i < 4; ++i) byte(static_cast<uint8_t>(v >> (8*i))); };
    auto wide = [&](uint64_t v) { for (unsigned i = 0; i < 8; ++i) byte(static_cast<uint8_t>(v >> (8*i))); };
    auto key = [&](const Key& k) { word(static_cast<uint32_t>(k.kind)); word(k.guest_address); word(k.ordinal); };
    word(0x56554c4b); word(1); word(static_cast<uint32_t>(snapshot.scope_));
    word(static_cast<uint32_t>(snapshot.controls_.size())); for (auto value : snapshot.controls_) wide(value);
    word(static_cast<uint32_t>(snapshot.resources_.size()));
    for (const auto& r : snapshot.resources_) {
        const auto& d = r.descriptor; key(d.key); wide(d.guest_extent); word(d.format); word(d.guest_format);
        word(d.width); word(d.height); word(d.depth); word(d.mip_levels); word(d.layers); word(d.samples);
        word(d.pitch); word(d.raster); word(d.aspect); for (auto c : d.component_map) word(c);
        word(static_cast<uint32_t>(d.semantic.size())); for (auto value : d.semantic) wide(value);
        wide(r.bytes.size()); for (auto value : r.bytes) byte(std::to_integer<uint8_t>(value)); out.resource_bytes += r.bytes.size();
    }
    word(static_cast<uint32_t>(snapshot.edges_.size()));
    for (const auto& e : snapshot.edges_) {
        word(e.role); word(e.slot); key(e.target); word(static_cast<uint32_t>(e.semantic.size())); for (auto value : e.semantic) wide(value);
    }
    output = std::move(out); error.clear(); return true;
}
} // namespace emucap_rpcs3::vulkan_device

#ifndef EMUCAP_VULKAN_SIDECAR_ONLY
namespace vk {
extern std::unordered_map<u32, std::unique_ptr<dma_block>> g_dma_pool;
extern data_heap g_upload_heap;
}
namespace emucap_rpcs3::vulkan_device {
struct NativeAccess {
    static void issue(Census& c, const char* text) {
        if (c.issues_.size() < 128 && std::find(c.issues_.begin(), c.issues_.end(), text) == c.issues_.end()) c.issues_.push_back(text);
    }
    static void image(Census& c, const vk::image* image, Descriptor d, bool ready = true, bool lazy = false, bool spilled = false) {
        if (c.resources_.size() >= max_resources) { issue(c, "NativeResource: bounded census exceeded"); return; }
        if (!image || !image->value) { issue(c, "NativeResource: absent authoritative image backing"); return; }
        Resource r; r.descriptor = std::move(d); r.image = image->value; r.layout = image->current_layout;
        r.queue_family = image->current_queue_family; r.ready = ready; r.lazy = lazy; r.spilled = spilled;
        auto& desc = r.descriptor;
        const auto& i = image->info;
        desc.format = i.format; desc.width = i.extent.width; desc.height = i.extent.height; desc.depth = i.extent.depth;
        desc.mip_levels = i.mipLevels; desc.layers = i.arrayLayers; desc.samples = i.samples;
        desc.aspect = image->aspect();
        const auto map = image->native_component_map;
        desc.component_map = {map.r, map.g, map.b, map.a};
        if (!(i.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) issue(c, "NativeResource: image lacks transfer-source readback usage");
        if (i.sharingMode != VK_SHARING_MODE_EXCLUSIVE) issue(c, "NativeResource: concurrent/external image ownership not covered");
        if (i.flags & (VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT |
            VK_IMAGE_CREATE_SPARSE_ALIASED_BIT | VK_IMAGE_CREATE_ALIAS_BIT | VK_IMAGE_CREATE_PROTECTED_BIT | VK_IMAGE_CREATE_DISJOINT_BIT))
            issue(c, "NativeResource: sparse/aliased/protected backing unverified");
        if (!texel_bytes(i.format)) issue(c, "NativeFormat: unsupported complete format conversion");
        if (i.samples != VK_SAMPLE_COUNT_1_BIT) issue(c, "NativeMSAA");
        if (!ready || lazy || spilled) issue(c, "NativeLazyOrSpilledBacking");
        for (const auto& existing : c.resources_) if (existing.descriptor.key == desc.key) {
            if (existing.image != r.image) issue(c, "NativeReference: overlapping logical resource versions unknown");
            return;
        }
        c.resources_.push_back(std::move(r));
    }
    static void buffer(Census& c, const vk::buffer* buffer, Key key, uint64_t bytes = 0, const volatile std::byte* host = nullptr) {
        if (c.resources_.size() >= max_resources) { issue(c, "NativeResource: bounded census exceeded"); return; }
        if (!buffer || !buffer->value) { issue(c, "NativeResource: absent authoritative buffer backing"); return; }
        Resource r; r.descriptor.key = key; r.buffer = buffer->value;
        r.buffer_bytes = bytes ? bytes : buffer->info.size; r.descriptor.guest_extent = r.buffer_bytes;
        r.existing_host_view = host; r.ready = true;
        if (r.buffer_bytes > buffer->info.size) issue(c, "NativeResource: logical buffer exceeds actual allocation");
        if (!host && !(buffer->info.usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) issue(c, "NativeBufferReadback: no transfer-source usage or existing full host view");
        for (const auto& existing : c.resources_) if (existing.descriptor.key == key) {
            if (existing.buffer != r.buffer) issue(c, "NativeReference: overlapping buffer versions unknown");
            return;
        }
        c.resources_.push_back(std::move(r));
    }
    static void surface(Census& c, const vk::render_target* rt, Kind kind) {
        if (!rt) { issue(c, "NativeReference: null surface"); return; }
        Descriptor d; d.key = {kind, rt->base_addr, 0};
        const auto range = rt->memory_range;
        d.guest_extent = range.valid() ? range.length() : 0; d.pitch = rt->rsx_pitch;
        d.raster = static_cast<uint32_t>(rt->raster_type);
        d.guest_format = kind == Kind::depth ? static_cast<uint32_t>(rt->format_info.gcm_depth_format) : static_cast<uint32_t>(rt->format_info.gcm_color_format);
        d.semantic = {rt->surface_width, rt->surface_height, rt->samples_x, rt->samples_y,
            rt->memory_usage_flags, rt->state_flags, rt->msaa_flags, rt->stencil_init_flags};
        const bool lazy = !rt->old_contents.empty() || rt->state_flags != rsx::surface_state_flags::ready ||
            rt->msaa_flags != rsx::surface_state_flags::ready || rt->resolve_surface != nullptr;
        if (rt->info.extent.width != rt->surface_width || rt->info.extent.height != rt->surface_height)
            issue(c, "NativeFormat: scaled surface canonical conversion unverified");
        image(c, rt, std::move(d), !lazy, lazy, rt->m_spilled_mem != nullptr);
    }
    static void edge(Census& c, uint32_t role, uint32_t slot, const vk::image* image, std::vector<uint64_t> semantic = {}) {
        if (!image) { issue(c, "NativeReference: unresolved bound image"); return; }
        const Resource* chosen = nullptr;
        for (const auto& r : c.resources_) if (r.image == image->value && (!chosen || r.descriptor.key < chosen->descriptor.key)) chosen = &r;
        if (!chosen) { issue(c, "NativeReference: bound image has no complete backing census"); return; }
        c.edges_.push_back({role, slot, chosen->descriptor.key, std::move(semantic)}); ++c.counts_[5];
    }
    static void commands(Census& c, const vk::command_buffer& command) {
        ++c.counts_[7];
        // Any open native command buffer is unknown, including a seemingly empty
        // buffer: flags do not account for every recorded vkCmd operation.
        if (command.is_open) issue(c, "NativeRecordedWork");
        if (command.commands && !command.is_open && !command.is_pending)
            issue(c, "NativeRecordedWork: closed/unsubmitted buffer lacks owner retirement proof");
        if (command.is_pending && (!command.m_submit_fence || !command.m_submit_fence->flushed.load()))
            issue(c, "NativeSubmissionUnacknowledged");
    }
    static bool collect(const VKGSRender& renderer, const Boundary& b, Census& output, std::string& error) {
        if (!b.generation || !b.all_writers_excluded || !b.workers_acknowledged || !b.owner_safe_point)
            return fail(error, "NativeCensus requires retained same-generation owner/world exclusion");
        Census c; c.scope_ = Scope::native_renderer; c.native_owner_ = &renderer; c.generation_ = b.generation;
        if (!renderer.is_initialized.load() || !renderer.m_device)
            return fail(error, "NativeLifecycle: initialized Vulkan device census required");
        if (typeid(renderer) != typeid(VKGSRender) && typeid(renderer) != typeid(named_thread<VKGSRender>))
            return fail(error, "NativeRenderer: unknown derived Vulkan backing");
        c.device_ = {renderer.m_device->gpu(), *renderer.m_device, renderer.m_device->get_graphics_queue(), renderer.m_device->get_graphics_queue_family()};
        const auto& rt = renderer.m_rtts;
        for (const auto& bucket : rt.m_render_targets_storage.m_data) for (const auto& [address, surface] : bucket) {
            (void)address; ++c.counts_[0]; NativeAccess::surface(c, surface.get(), Kind::color);
        }
        c.covered_ |= 1;
        for (const auto& bucket : rt.m_depth_stencil_storage.m_data) for (const auto& [address, surface] : bucket) {
            (void)address; ++c.counts_[1]; NativeAccess::surface(c, surface.get(), Kind::depth);
        }
        if (!rt.orphaned_surfaces.empty() || !rt.superseded_surfaces.empty() || !rt.invalidated_resources.empty())
            issue(c, "NativeReference: orphaned/superseded/invalidated surface reachability unresolved");
        for (const auto& entry : rt.m_dma_block.m_buffer_list) if (entry.bo) issue(c, "NativeSurfaceDmaBacking: full valid byte ranges unproven");
        c.covered_ |= 2;
        const auto& textures = renderer.m_texture_cache;
        for (const auto& block : textures.m_storage) for (const auto& texture : block) {
            if (!texture.exists()) continue;
            ++c.counts_[2];
            const auto range = texture.get_section_range();
            Descriptor d; d.key = {Kind::texture, range.start, 0}; d.guest_extent = range.valid() ? range.length() : 0;
            d.pitch = texture.get_rsx_pitch(); d.guest_format = texture.get_gcm_format(); d.raster = texture.is_swizzled();
            d.semantic = {static_cast<uint32_t>(texture.get_context()), static_cast<uint32_t>(texture.get_image_type()),
                static_cast<uint32_t>(texture.get_view_flags()), texture.dirty, texture.synchronized, texture.flushed,
                texture.pack_unpack_swap_bytes, static_cast<uint32_t>(texture.get_memory_read_flags()),
                range.start, range.length(), texture.width, texture.height, texture.depth, texture.mipmaps,
                texture.real_pitch, texture.rsx_pitch, texture.gcm_format, texture.swizzled, texture.speculatively_flushed};
            d.semantic.push_back(static_cast<uint32_t>(texture.get_protection()));
            d.semantic.push_back(texture.is_locked());
            if (!texture.flush_exclusions.empty()) issue(c, "NativeTextureContinuation: excluded guest ranges unprojected");
            const auto* source = texture.vram_texture;
            // An external RT section must resolve to the same logical backing.
            if (!texture.managed_texture) {
                if (!source) issue(c, "NativeReference: missing external texture backing");
                else edge(c, 10, range.start, source, d.semantic);
            } else image(c, source, std::move(d), !texture.dirty);
        }
        if (!textures.m_temporary_subresource_cache.empty() || !textures.m_uncached_subresources.empty())
            issue(c, "NativeTemporarySubresources: complete guest-reference closure unverified");
        c.covered_ |= 4;
        // These allocations are not necessarily reconstructible from CURRENT
        // guest RAM: the weak vertex cache only fingerprints its first u64.
        // Only a never-allocated heap has a proven absence of retained bytes.
        const vk::data_heap* heaps[] = {&renderer.m_attrib_ring_info, &renderer.m_fragment_constants_ring_info,
            &renderer.m_transform_constants_ring_info, &renderer.m_fragment_env_ring_info, &renderer.m_vertex_env_ring_info,
            &renderer.m_fragment_texture_params_ring_info, &renderer.m_vertex_layout_ring_info, &renderer.m_index_buffer_ring_info,
            &renderer.m_texture_upload_buffer_ring_info, &renderer.m_raster_env_ring_info, &renderer.m_instancing_buffer_ring_info,
            &renderer.m_fragment_instructions_buffer, &renderer.m_vertex_instructions_buffer, &vk::g_upload_heap};
        for (const auto* heap : heaps) if (heap->heap &&
            (heap->get_current_put_pos_minus_one() != heap->size() - 1 || heap->is_dirty()))
            issue(c, "NativeDerivedBacking: retained upload/cache byte ranges not sealed");
        std::vector<const vk::dma_block*> heads;
        for (const auto& [address, block] : vk::g_dma_pool) {
            (void)address; ++c.counts_[3]; const auto* head = block ? block->head() : nullptr;
            if (!head) { issue(c, "NativeReference: missing DMA block head"); continue; }
            if (std::find(heads.begin(), heads.end(), head) != heads.end()) continue;
            heads.push_back(head);
            if (typeid(*head) != typeid(vk::dma_block) || !head->allocated_memory) { issue(c, "NativeExternalDmaBacking"); continue; }
            const auto bytes = head->allocated_memory->info.size;
            if (head->base_address < 0xc0000000u && (bytes > UINT32_MAX || !vm::check_addr(head->base_address, 0, static_cast<u32>(bytes))))
                issue(c, "NativeDmaBacking: sparse full-range initialization unproven");
            buffer(c, head->allocated_memory.get(), {Kind::dma, head->base_address, 0});
        }
        c.covered_ |= 8;
        if (renderer.m_host_dma_ctrl) {
            ++c.counts_[4];
            if (!renderer.m_host_dma_ctrl->m_job_queue.empty()) issue(c, "NativeHostDmaContinuation: queued callback references unprojected");
            const auto* host = renderer.m_host_dma_ctrl->m_host_context_ptr;
            if (!host) issue(c, "NativeHostDmaBacking: missing existing host view");
            else buffer(c, renderer.m_host_object_data.get(), {Kind::host_labels, 0, 0}, sizeof(rsx::host_gpu_context_t),
                reinterpret_cast<const volatile std::byte*>(host));
        } else if (renderer.m_host_object_data) issue(c, "NativeHostDmaBacking: buffer has no typed owner");
        if (renderer.m_cond_render_buffer) { ++c.counts_[4]; buffer(c, renderer.m_cond_render_buffer.get(), {Kind::conditional, 0, 0}); }
        c.covered_ |= 16;
        for (uint32_t i = 0; i < rt.m_bound_render_targets.size(); ++i) if (rt.m_bound_render_targets[i].second)
            edge(c, 1, i, rt.m_bound_render_targets[i].second);
        if (rt.m_bound_depth_stencil.second) edge(c, 2, 0, rt.m_bound_depth_stencil.second);
        auto sampled = [&](const auto& slots, uint32_t role) {
            for (uint32_t i = 0; i < slots.size(); ++i) if (slots[i]) {
                const auto* desc = dynamic_cast<const vk::texture_cache::sampled_image_descriptor*>(slots[i].get());
                if (!desc || !desc->image_handle) { issue(c, "NativeReference: deferred/unknown sampled image"); continue; }
                const auto& view = *desc->image_handle;
                std::vector<uint64_t> values{view.info.viewType, view.info.format, view.info.components.r, view.info.components.g, view.info.components.b, view.info.components.a,
                    view.info.subresourceRange.aspectMask, view.info.subresourceRange.baseMipLevel, view.info.subresourceRange.levelCount,
                    view.info.subresourceRange.baseArrayLayer, view.info.subresourceRange.layerCount,
                    static_cast<uint32_t>(desc->upload_context), static_cast<uint32_t>(desc->image_type),
                    static_cast<uint32_t>(desc->format_class), desc->samples, desc->ref_address, desc->flag, desc->texcoord_xform.clamp,
                    desc->format_ex.format_bits, desc->format_ex.features, desc->format_ex.encoded_remap,
                    desc->format_ex.texel_remap_control, desc->format_ex.host_features};
                for (float value : desc->texcoord_xform.scale) values.push_back(std::bit_cast<uint32_t>(value));
                for (float value : desc->texcoord_xform.bias) values.push_back(std::bit_cast<uint32_t>(value));
                if (desc->texcoord_xform.clamp) {
                    for (float value : desc->texcoord_xform.clamp_min) values.push_back(std::bit_cast<uint32_t>(value));
                    for (float value : desc->texcoord_xform.clamp_max) values.push_back(std::bit_cast<uint32_t>(value));
                }
                if (!desc->m_texcoord_xform_stack.empty()) issue(c, "NativeReference: retained sampler transform continuation unprojected");
                edge(c, role, i, view.m_resource, std::move(values));
                if (desc->samples != 1 || desc->is_cyclic_reference) issue(c, "NativeReference: sampled MSAA/cyclic reference unsupported");
            }
        };
        sampled(renderer.fs_sampler_state, 3); sampled(renderer.vs_sampler_state, 4);
        c.covered_ |= 32;
        if (renderer.m_occlusion_query_active || renderer.m_active_query_info || renderer.host_queries_active ||
            renderer.m_current_task || !renderer.m_pending_writes.empty() || !renderer.cond_render_ctrl.eval_sources.empty() || renderer.cond_render_ctrl.hw_cond_active)
            issue(c, "NativeGpuQueries");
        for (const auto& mapping : renderer.m_occlusion_map) if (!mapping.indices.empty()) issue(c, "NativeGpuQueries");
        if (renderer.m_occlusion_query_manager) for (const auto& slot : renderer.m_occlusion_query_manager->query_slot_status) {
            if (slot.pool || slot.active) { ++c.counts_[6]; issue(c, "NativeGpuQueries"); }
        }
        if (!renderer.m_locked_pages[0].empty() || !renderer.m_locked_pages[1].empty() || renderer.m_critical_reports_in_flight.load())
            issue(c, "NativeReports: protected/pending query backing unsupported");
        c.controls_ = {renderer.unit_enabled, renderer.surface_active, renderer.stats_enabled, renderer.zpass_count_enabled,
            renderer.m_statistics_tag_id, renderer.cond_render_ctrl.enabled, renderer.cond_render_ctrl.eval_failed,
            renderer.cond_render_ctrl.eval_address, renderer.cond_render_ctrl.reserved,
            renderer.m_sync_tag, renderer.m_timer,
            renderer.m_pages_accessed[0].load(), renderer.m_pages_accessed[1].load()};
        for (const auto& stat : renderer.m_statistics_map) { c.controls_.push_back(stat.result); c.controls_.push_back(stat.flags); }
        for (const auto& q : renderer.m_occlusion_query_data) {
            if (q.pending || q.active || q.owned) issue(c, "NativeGpuQueries");
            // Inactive/free timestamps are stale host scheduling clocks. Any
            // live/timed report was rejected above; never hash these clocks.
            c.controls_.insert(c.controls_.end(), {q.result, q.num_draws, q.data_type, q.sync_tag, q.pending, q.active, q.owned});
        }
        auto free_queries = renderer.m_free_occlusion_pool;
        c.controls_.push_back(free_queries.size());
        std::array<bool, rsx::reports::occlusion_query_count> seen{};
        while (!free_queries.empty()) {
            const auto* q = free_queries.top(); free_queries.pop();
            size_t slot = 0;
            while (slot < renderer.m_occlusion_query_data.size() && q != &renderer.m_occlusion_query_data[slot]) ++slot;
            if (slot == seen.size() || seen[slot]) { issue(c, "NativeReference: unknown/duplicate logical query slot"); continue; }
            seen[slot] = true; c.controls_.push_back(slot);
        }
        if (std::find(seen.begin(), seen.end(), false) != seen.end() || renderer.m_statistics_tag_id >= rsx::reports::max_stat_registers)
            issue(c, "NativeGpuQueries: inconsistent inactive logical ownership");
        c.covered_ |= 64;
        for (const auto& cb : renderer.m_primary_cb_list.m_cb_list) commands(c, cb);
        for (const auto& cb : renderer.m_secondary_cb_list.m_cb_list) commands(c, cb);
        if (const auto* async = g_fxo->try_get<vk::AsyncTaskScheduler>()) {
            for (const auto& cb : async->m_async_command_queue) commands(c, cb);
            if (async->m_current_cb || async->m_sync_required.load()) issue(c, "NativeRecordedWork");
        }
        if (renderer.async_tasks_pending.load() || renderer.m_queue_status || renderer.m_flush_requests.pending()) issue(c, "NativeWorkerContinuation");
        if (!renderer.m_queued_frames.empty()) issue(c, "NativePresentationContinuation");
        c.covered_ |= 128;
        output = std::move(c); error.clear(); return true;
    }
};
bool census(const VKGSRender& renderer, const Boundary& b, Census& output, std::string& error) {
    return renderer.emucap_vulkan_census(b, output, error);
}
bool prepare_owner(VKGSRender& renderer, std::shared_ptr<Ticket> ticket, const Boundary& b, std::string& error) {
    if (!ticket) return fail(error, "Vulkan preparation ticket absent");
    auto reject = [&] {
        { std::lock_guard lock(ticket->mutex_);
          if (ticket->state_ == TicketState::requested) {
              ticket->state_ = TicketState::failed; ticket->error_ = error;
          } }
        ticket->changed_.notify_all(); return false;
    };
    if (!renderer.is_current_thread() || !renderer.external_interrupt_lock.load() || renderer.external_interrupt_ack.load()) {
        error = "Vulkan preparation must run on RSX owner at the pre-ack safe seam"; return reject();
    }
    Census c;
    if (!census(renderer, b, c, error)) return reject();
    return prepare(*ticket, c, b, error);
}
}
bool VKGSRender::emucap_vulkan_census(const emucap_rpcs3::vulkan_device::Boundary& b,
    emucap_rpcs3::vulkan_device::Census& output, std::string& error) const {
    return emucap_rpcs3::vulkan_device::NativeAccess::collect(*this, b, output, error);
}
#endif
