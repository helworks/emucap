// SPDX-License-Identifier: GPL-2.0-or-later
#include <vulkan/vulkan.h>
#include "emucap_rpcs3_vulkan_device.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <thread>

using namespace emucap_rpcs3::vulkan_device;
namespace {
unsigned checks = 0;
std::atomic<bool> pure{false};
std::atomic<unsigned> gpu_calls{0};
std::mutex gate_mutex;
std::condition_variable gate_changed;
unsigned gate_block = 0;
bool gate_entered = false, gate_release = false;
std::mutex fault_mutex;
std::condition_variable fault_changed;
bool fault_active=false, fault_release=false, fault_completed=false;
unsigned fault_queries=0, fault_destroys=0;
VkEvent fault_event=VK_NULL_HANDLE;
VkFence fault_fence=VK_NULL_HANDLE;
void destroying() {
    std::lock_guard lock(fault_mutex);
    if (!fault_active) return;
    if (!fault_completed) {
        std::cerr << "P1 REGRESSION: staging freed after repeated fence errors without actual completion\n";
        std::abort(); // Stop BEFORE invoking the unsafe real Vulkan destroy.
    }
    ++fault_destroys;
}
void gate(unsigned point) {
    std::unique_lock lock(gate_mutex);
    if (gate_block != point) return;
    gate_entered=true; gate_changed.notify_all();
    gate_changed.wait(lock,[] { return gate_release; });
}
void check(bool value, const char* why) {
    ++checks;
    if (!value) { std::cerr << "FAIL " << checks << ": " << why << '\n'; std::abort(); }
}
void called() {
    ++gpu_calls;
    if (pure) { std::cerr << "GPU call in immutable capture\n"; std::abort(); }
}
void ok(VkResult value) {
    if (value != VK_SUCCESS) { std::cerr << "VkResult=" << value << '\n'; std::abort(); }
}
}
extern "C" {
VkResult __real_vkDeviceWaitIdle(VkDevice);
VkResult __wrap_vkDeviceWaitIdle(VkDevice d) {
    called();
    gate(1);
    return __real_vkDeviceWaitIdle(d);
}
VkResult __real_vkQueueSubmit(VkQueue,uint32_t,const VkSubmitInfo*,VkFence);
VkResult __wrap_vkQueueSubmit(VkQueue q,uint32_t n,const VkSubmitInfo* s,VkFence f) {
    called(); const auto result=__real_vkQueueSubmit(q,n,s,f);
    { std::lock_guard lock(fault_mutex); if(fault_active&&result==VK_SUCCESS)fault_fence=f; }
    return result;
}
VkResult __real_vkBeginCommandBuffer(VkCommandBuffer,const VkCommandBufferBeginInfo*);
VkResult __wrap_vkBeginCommandBuffer(VkCommandBuffer c,const VkCommandBufferBeginInfo* b) {
    called(); const auto result=__real_vkBeginCommandBuffer(c,b);
    std::lock_guard lock(fault_mutex);
    if(fault_active&&result==VK_SUCCESS)
        vkCmdWaitEvents(c,1,&fault_event,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,nullptr,0,nullptr,0,nullptr);
    return result;
}
VkResult __real_vkGetFenceStatus(VkDevice,VkFence);
VkResult __wrap_vkGetFenceStatus(VkDevice d,VkFence f) {
    called(); gate(2);
    { std::unique_lock lock(fault_mutex); if(fault_active) {
        ++fault_queries; fault_changed.notify_all();
        if(fault_queries<=3)return VK_ERROR_OUT_OF_HOST_MEMORY;
        fault_changed.wait(lock,[] { return fault_release; });
    } }
    const auto result=__real_vkGetFenceStatus(d,f);
    { std::lock_guard lock(fault_mutex); if(fault_active&&result==VK_SUCCESS)fault_completed=true; }
    return result;
}
void __real_vkDestroyFence(VkDevice,VkFence,const VkAllocationCallbacks*);
void __wrap_vkDestroyFence(VkDevice d,VkFence f,const VkAllocationCallbacks* a) { called(); destroying(); __real_vkDestroyFence(d,f,a); }
void __real_vkDestroyCommandPool(VkDevice,VkCommandPool,const VkAllocationCallbacks*);
void __wrap_vkDestroyCommandPool(VkDevice d,VkCommandPool p,const VkAllocationCallbacks* a) { called(); destroying(); __real_vkDestroyCommandPool(d,p,a); }
void __real_vkDestroyBuffer(VkDevice,VkBuffer,const VkAllocationCallbacks*);
void __wrap_vkDestroyBuffer(VkDevice d,VkBuffer b,const VkAllocationCallbacks* a) { called(); destroying(); __real_vkDestroyBuffer(d,b,a); }
void __real_vkFreeMemory(VkDevice,VkDeviceMemory,const VkAllocationCallbacks*);
void __wrap_vkFreeMemory(VkDevice d,VkDeviceMemory m,const VkAllocationCallbacks* a) { called(); destroying(); __real_vkFreeMemory(d,m,a); }
VkResult __real_vkMapMemory(VkDevice,VkDeviceMemory,VkDeviceSize,VkDeviceSize,VkMemoryMapFlags,void**);
VkResult __wrap_vkMapMemory(VkDevice d,VkDeviceMemory m,VkDeviceSize o,VkDeviceSize n,VkMemoryMapFlags f,void** p) {
    called(); return __real_vkMapMemory(d,m,o,n,f,p);
}
void __real_vkCmdCopyImageToBuffer(VkCommandBuffer,VkImage,VkImageLayout,VkBuffer,uint32_t,const VkBufferImageCopy*);
void __wrap_vkCmdCopyImageToBuffer(VkCommandBuffer c,VkImage i,VkImageLayout l,VkBuffer b,uint32_t n,const VkBufferImageCopy* p) {
    called(); __real_vkCmdCopyImageToBuffer(c,i,l,b,n,p);
}
void __real_vkCmdCopyBuffer(VkCommandBuffer,VkBuffer,VkBuffer,uint32_t,const VkBufferCopy*);
void __wrap_vkCmdCopyBuffer(VkCommandBuffer c,VkBuffer a,VkBuffer b,uint32_t n,const VkBufferCopy* p) {
    called(); __real_vkCmdCopyBuffer(c,a,b,n,p);
}
}
namespace {
struct Context {
    VkInstance instance{};
    Device device;
    VkCommandPool pool{};
    Context() {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ii.pApplicationInfo = &app;
        ok(vkCreateInstance(&ii,nullptr,&instance));
        uint32_t n = 0; ok(vkEnumeratePhysicalDevices(instance,&n,nullptr)); check(n != 0,"real Vulkan physical device");
        std::vector<VkPhysicalDevice> devices(n); ok(vkEnumeratePhysicalDevices(instance,&n,devices.data())); device.physical = devices[0];
        VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(device.physical,&properties);
        std::cout << "actual Vulkan renderer: " << properties.deviceName << '\n';
        check(properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU,"lavapipe CPU renderer");
        vkGetPhysicalDeviceQueueFamilyProperties(device.physical,&n,nullptr);
        std::vector<VkQueueFamilyProperties> families(n); vkGetPhysicalDeviceQueueFamilyProperties(device.physical,&n,families.data());
        auto found = std::find_if(families.begin(),families.end(),[](const auto& f) { return f.queueFlags & VK_QUEUE_GRAPHICS_BIT; });
        check(found != families.end(),"actual graphics queue"); device.graphics_family = static_cast<uint32_t>(found-families.begin());
        float priority = 1;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qi.queueFamilyIndex = device.graphics_family; qi.queueCount = 1; qi.pQueuePriorities = &priority;
        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi;
        ok(vkCreateDevice(device.physical,&di,nullptr,&device.logical)); vkGetDeviceQueue(device.logical,device.graphics_family,0,&device.graphics);
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; pi.queueFamilyIndex = device.graphics_family;
        ok(vkCreateCommandPool(device.logical,&pi,nullptr,&pool));
    }
    uint32_t memory_type(uint32_t bits,VkMemoryPropertyFlags flags) const {
        VkPhysicalDeviceMemoryProperties p{}; vkGetPhysicalDeviceMemoryProperties(device.physical,&p);
        for (uint32_t i=0;i<p.memoryTypeCount;++i) if ((bits&(1u<<i)) && (p.memoryTypes[i].propertyFlags&flags)==flags) return i;
        std::abort();
    }
    VkCommandBuffer begin() {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; ai.commandPool=pool; ai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount=1;
        VkCommandBuffer cmd{}; ok(vkAllocateCommandBuffers(device.logical,&ai,&cmd));
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; ok(vkBeginCommandBuffer(cmd,&bi)); return cmd;
    }
    void submit(VkCommandBuffer cmd) {
        ok(vkEndCommandBuffer(cmd)); VkSubmitInfo s{VK_STRUCTURE_TYPE_SUBMIT_INFO}; s.commandBufferCount=1; s.pCommandBuffers=&cmd;
        ok(vkQueueSubmit(device.graphics,1,&s,VK_NULL_HANDLE));
        // No host deadline: completion is an actual Vulkan result.
        ok(vkQueueWaitIdle(device.graphics));
        vkFreeCommandBuffers(device.logical,pool,1,&cmd);
    }
    ~Context() { ok(vkDeviceWaitIdle(device.logical)); vkDestroyCommandPool(device.logical,pool,nullptr); vkDestroyDevice(device.logical,nullptr); vkDestroyInstance(instance,nullptr); }
};
std::vector<std::byte> pattern(size_t n,uint8_t seed) {
    std::vector<std::byte> out(n); for (size_t i=0;i<n;++i) out[i]=std::byte(static_cast<uint8_t>(seed+29*i+(i>>3))); return out;
}
struct Buffer {
    Context& c; VkBuffer handle{}; VkDeviceMemory memory{}; std::byte* mapped{}; std::vector<std::byte> bytes;
    Buffer(Context& ctx,size_t size,uint8_t seed):c(ctx),bytes(pattern(size,seed)) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bi.size=size; bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
        ok(vkCreateBuffer(c.device.logical,&bi,nullptr,&handle)); VkMemoryRequirements req{}; vkGetBufferMemoryRequirements(c.device.logical,handle,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size;
        ai.memoryTypeIndex=c.memory_type(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        ok(vkAllocateMemory(c.device.logical,&ai,nullptr,&memory)); ok(vkBindBufferMemory(c.device.logical,handle,memory,0));
        void* p=nullptr; ok(vkMapMemory(c.device.logical,memory,0,VK_WHOLE_SIZE,0,&p)); mapped=static_cast<std::byte*>(p); std::memcpy(mapped,bytes.data(),size);
    }
    Resource resource(Key key) const { Resource r; r.descriptor.key=key; r.descriptor.guest_extent=bytes.size(); r.buffer=handle; r.buffer_bytes=bytes.size(); r.ready=true; return r; }
    ~Buffer() { vkUnmapMemory(c.device.logical,memory); vkDestroyBuffer(c.device.logical,handle,nullptr); vkFreeMemory(c.device.logical,memory,nullptr); }
};
struct Image {
    Context& c; VkImage handle{}; VkDeviceMemory memory{}; VkFormat format; uint32_t bpp; std::vector<std::byte> bytes;
    Image(Context& ctx,VkFormat fmt,uint32_t texel,uint8_t seed):c(ctx),format(fmt),bpp(texel),bytes(pattern(80*bpp,seed)) {
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; ii.imageType=VK_IMAGE_TYPE_2D; ii.format=format; ii.extent={8,4,1}; ii.mipLevels=2; ii.arrayLayers=2;
        ii.samples=VK_SAMPLE_COUNT_1_BIT; ii.tiling=VK_IMAGE_TILING_OPTIMAL; ii.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ii.sharingMode=VK_SHARING_MODE_EXCLUSIVE; ii.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        ok(vkCreateImage(c.device.logical,&ii,nullptr,&handle)); VkMemoryRequirements req{}; vkGetImageMemoryRequirements(c.device.logical,handle,&req);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ai.allocationSize=req.size; ai.memoryTypeIndex=c.memory_type(req.memoryTypeBits,0);
        ok(vkAllocateMemory(c.device.logical,&ai,nullptr,&memory)); ok(vkBindImageMemory(c.device.logical,handle,memory,0));
        Buffer upload(c,bytes.size(),seed);
        auto cmd=c.begin(); VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=handle; barrier.subresourceRange={aspect(),0,2,0,2};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkBufferImageCopy regions[2]{};
        regions[0].imageSubresource={aspect(),0,0,2}; regions[0].imageExtent={8,4,1};
        regions[1].bufferOffset=64*bpp; regions[1].imageSubresource={aspect(),1,0,2}; regions[1].imageExtent={4,2,1};
        vkCmdCopyBufferToImage(cmd,upload.handle,handle,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,2,regions);
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier); c.submit(cmd);
    }
    uint32_t aspect() const { return format==VK_FORMAT_D16_UNORM?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT; }
    Resource resource(uint32_t addr) const {
        Resource r; r.image=handle; r.layout=VK_IMAGE_LAYOUT_GENERAL; r.queue_family=c.device.graphics_family; r.ready=true;
        auto& d=r.descriptor; d.key={format==VK_FORMAT_D16_UNORM?Kind::depth:Kind::texture,addr,0}; d.guest_extent=bytes.size();
        d.format=format; d.width=8; d.height=4; d.mip_levels=2; d.layers=2; d.pitch=8*bpp; d.aspect=aspect(); d.semantic={0x1020304050607080ull}; return r;
    }
    ~Image() { vkDestroyImage(c.device.logical,handle,nullptr); vkFreeMemory(c.device.logical,memory,nullptr); }
};
Boundary boundary{31,true,true,true};
std::shared_ptr<const Snapshot> seal(Device device,const std::vector<Resource>& resources,const std::vector<Edge>& edges={}) {
    auto c=explicit_census(device,boundary.generation,resources,edges); Ticket t(boundary.generation); std::string error;
    if (!prepare(t,c,boundary,error)) { std::cerr<<error<<'\n'; std::abort(); }
    std::shared_ptr<const Snapshot> s; check(t.wait(s,error),"successful ticket publishes snapshot"); check(s&&t.state()==TicketState::ready,"sealed immutable ready lifecycle"); return s;
}
Output observe(const Snapshot& s) {
    Output out; std::string error; const auto before=gpu_calls.load(); pure=true;
    bool success=capture(s,boundary.generation,out,error); pure=false;
    check(success&&error.empty(),"pure sealed capture succeeds"); check(gpu_calls==before,"capture has zero Vulkan calls"); return out;
}
std::map<Key,std::vector<std::byte>> payloads(const Output& out) {
    size_t pos=0; auto word=[&] { if(pos+4>out.canonical.size())std::abort(); uint32_t v=0; for(unsigned i=0;i<4;++i)v|=std::to_integer<uint32_t>(out.canonical[pos++])<<(8*i); return v; };
    auto wide=[&] { uint64_t a=word(),b=word(); return a|(b<<32); };
    (void)word(); (void)word(); (void)word(); uint32_t n=word(); pos+=8*n; n=word(); std::map<Key,std::vector<std::byte>> result;
    for(uint32_t i=0;i<n;++i) {
        Key key{static_cast<Kind>(word()),word(),word()}; (void)wide();
        for(unsigned j=0;j<15;++j)(void)word();
        uint32_t semantic=word(); pos+=8*semantic; uint64_t bytes=wide(); check(bytes<=out.canonical.size()-pos,"full resource payload in bounds");
        result[key]={out.canonical.begin()+pos,out.canonical.begin()+pos+bytes}; pos+=bytes;
    }
    return result;
}
void rejected(Device device,std::vector<Resource> resources,std::vector<Edge> edges,const char* reason,Boundary b=boundary) {
    Ticket t(boundary.generation); auto c=explicit_census(device,boundary.generation,std::move(resources),std::move(edges));
    std::string error; auto before=gpu_calls.load(); check(!prepare(t,c,b,error),reason); check(!error.empty(),"typed rejection has cause");
    check(t.state()==TicketState::failed,"unsupported preparation marks failed"); check(gpu_calls==before,"unsupported state rejected before GPU calls");
    std::shared_ptr<const Snapshot> s; check(!t.wait(s,error)&&!s,"failure publishes no partial snapshot");
}
}
int main() {
    Context context; Buffer buffer(context,64,91); Buffer labels(context,56,31);
    const std::pair<VkFormat,uint32_t> formats[]={{VK_FORMAT_R8_UNORM,1},{VK_FORMAT_R8G8_UNORM,2},
        {VK_FORMAT_R5G6B5_UNORM_PACK16,2},{VK_FORMAT_B5G6R5_UNORM_PACK16,2},{VK_FORMAT_D16_UNORM,2},
        {VK_FORMAT_R8G8B8A8_UNORM,4},{VK_FORMAT_B8G8R8A8_UNORM,4},{VK_FORMAT_R8G8B8A8_SRGB,4},{VK_FORMAT_B8G8R8A8_SRGB,4}};
    std::vector<std::unique_ptr<Image>> images; std::vector<Resource> resources;
    std::map<Key,std::vector<std::byte>> expected;
    for(const auto& [fmt,bpp]:formats) {
        images.push_back(std::make_unique<Image>(context,fmt,bpp,static_cast<uint8_t>(images.size()*17)));
        auto r=images.back()->resource(0xc0010000u+static_cast<uint32_t>(images.size())*0x1000);
        expected[r.descriptor.key]=images.back()->bytes; resources.push_back(r);
    }
    auto br=buffer.resource({Kind::dma,0x100000,0}); resources.push_back(br); expected[br.descriptor.key]=buffer.bytes;
    auto hr=labels.resource({Kind::host_labels,0,0}); hr.existing_host_view=labels.mapped; resources.push_back(hr); expected[hr.descriptor.key]=labels.bytes;
    std::vector<Edge> edges{{1,0,resources[0].descriptor.key,{1,2,3}},{1,1,resources[1].descriptor.key,{4,5,6}}};
    // Submit actual guest-like GPU writes without waiting here. Preparation
    // must observe their completion before copying; this command is retained
    // in the fixture pool until final actual completion and teardown.
    std::memset(buffer.mapped,0,buffer.bytes.size());
    auto pending=context.begin();
    vkCmdUpdateBuffer(pending,buffer.handle,0,buffer.bytes.size(),buffer.bytes.data());
    ok(vkEndCommandBuffer(pending));
    VkSubmitInfo submitted{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submitted.commandBufferCount=1; submitted.pCommandBuffers=&pending;
    ok(vkQueueSubmit(context.device.graphics,1,&submitted,VK_NULL_HANDLE));
    auto snapshot=seal(context.device,resources,edges); auto baseline=observe(*snapshot);
    check(snapshot->scope()==Scope::explicit_resources,"test scope cannot certify native census");
    check(snapshot->resource_count()==resources.size(),"every backing sealed");
    check(payloads(baseline)==expected,"all bytes of all nine known formats, mips/layers and buffers exact");
    uint64_t bytes=0; for(const auto& [key,p]:expected) { (void)key; bytes+=p.size(); }
    check(baseline.resource_bytes==bytes,"complete byte count excludes staging alignment padding");
    check(observe(*snapshot)==baseline,"repeat immutable projection stable");
    check(std::equal(buffer.bytes.begin(),buffer.bytes.end(),buffer.mapped)&&std::equal(labels.bytes.begin(),labels.bytes.end(),labels.mapped),"preparation preserves native-source bytes");
    // Re-read actual images after restoration; source layout bookkeeping remains unchanged.
    check(observe(*seal(context.device,resources,edges))==baseline,"source image contents/layout restored for repeat sidecar");
    auto reverse=resources; std::reverse(reverse.begin(),reverse.end()); auto reversed_edges=edges; std::reverse(reversed_edges.begin(),reversed_edges.end());
    check(observe(*seal(context.device,reverse,reversed_edges))==baseline,"unordered census iteration canonicalized");
    Buffer relocated(context,64,91); auto alias=resources; alias[images.size()]=relocated.resource(br.descriptor.key);
    check(relocated.handle!=buffer.handle,"actual relocated buffer handle differs");
    check(observe(*seal(context.device,alias,edges))==baseline,"host handle relocation excluded from projection");
    Image relocated_image(context,VK_FORMAT_R8_UNORM,1,0); alias=resources; alias[0]=relocated_image.resource(resources[0].descriptor.key.guest_address);
    check(relocated_image.handle!=images[0]->handle,"actual relocated image handle differs");
    check(observe(*seal(context.device,alias,edges))==baseline,"image allocation relocation stable");
    buffer.mapped[63]^=std::byte{1}; auto changed=observe(*seal(context.device,resources,edges));
    check(changed.digest!=baseline.digest,"last actual GPU buffer byte changes digest");
    check(observe(*snapshot)==baseline,"sealed snapshot owns bytes after live source mutation"); buffer.mapped[63]^=std::byte{1};
    alias=resources; alias[0].descriptor.pitch++; check(observe(*seal(context.device,alias,edges)).digest!=baseline.digest,"one guest descriptor field changes projection");
    auto altered_edges=edges; std::swap(altered_edges[0].target,altered_edges[1].target);
    check(observe(*seal(context.device,resources,altered_edges)).digest!=baseline.digest,"logical binding slot order changes projection");
    Output unchanged=baseline; std::string error; pure=true; bool success=capture(*snapshot,32,unchanged,error); pure=false;
    check(!success&&unchanged==baseline&&!error.empty(),"stale generation fails atomically");
    for(unsigned mode=0;mode<11;++mode) {
        alias=resources;
        switch(mode) {
        case 0: alias[0].descriptor.samples=4; break;
        case 1: alias[0].lazy=true; break;
        case 2: alias[0].spilled=true; break;
        case 3: alias[0].ready=false; break;
        case 4: alias[0].descriptor.format=VK_FORMAT_D24_UNORM_S8_UINT; break;
        case 5: alias[0].descriptor.guest_extent=0; break;
        case 6: alias[0].queue_family=context.device.graphics_family+1; break;
        case 7: alias[0].layout=VK_IMAGE_LAYOUT_UNDEFINED; break;
        case 8: alias.push_back(alias[0]); break;
        case 9: alias[0].descriptor.aspect=VK_IMAGE_ASPECT_STENCIL_BIT; break;
        case 10: alias[0].descriptor.key.kind=static_cast<Kind>(99); break;
        }
        rejected(context.device,alias,edges,"unsupported backing explicitly rejected");
    }
    auto missing=edges; missing[0].target.guest_address=0; rejected(context.device,resources,missing,"unknown reference rejected");
    auto duplicate=edges; duplicate.push_back(edges[0]); rejected(context.device,resources,duplicate,"duplicate logical binding rejected");
    auto invalid=boundary; invalid.workers_acknowledged=false; rejected(context.device,resources,edges,"worker acknowledgement required",invalid);
    invalid=boundary; invalid.owner_safe_point=false; rejected(context.device,resources,edges,"owner safe point required",invalid);
    invalid=boundary; invalid.all_writers_excluded=false; rejected(context.device,resources,edges,"world writer exclusion required",invalid);
    alias={br}; alias[0].buffer_bytes=3; rejected(context.device,alias,{},"unknown full buffer extent rejected");
    Ticket cancelled(31); cancelled.cancel(); std::shared_ptr<const Snapshot> absent;
    check(!cancelled.wait(absent,error)&&!absent,"requested cancellation wakes waiter");
    auto census=explicit_census(context.device,31,resources,edges); check(!prepare(cancelled,census,boundary,error),"cancelled ticket cannot be claimed");
    for(unsigned point: {1u,2u}) {
        Ticket running(31); bool owner_success=true; std::string owner_error;
        { std::lock_guard lock(gate_mutex); gate_block=point; gate_entered=gate_release=false; }
        std::thread owner([&] { owner_success=prepare(running,census,boundary,owner_error); });
        { std::unique_lock lock(gate_mutex); gate_changed.wait(lock,[] { return gate_entered; }); }
        check(running.state()==TicketState::preparing,"owner has claimed preparation"); running.cancel();
        check(!running.wait(absent,error)&&!absent,"cancellation wakes requester during actual owner/GPU completion");
        { std::lock_guard lock(gate_mutex); gate_release=true; } gate_changed.notify_all(); owner.join();
        { std::lock_guard lock(gate_mutex); gate_block=0; }
        check(!owner_success&&running.state()==TicketState::cancelled,"cancelled owner retains lifetime then never late-publishes");
        check(!running.wait(absent,error)&&!absent,"no snapshot after cancelled completion");
    }
    // Actual submitted sidecar work waits for a host-signaled Vulkan event.
    // Three injected memory errors span prepare's first poll and destructor
    // cleanup; the fourth status call blocks until we inspect retained objects.
    VkEventCreateInfo event_info{VK_STRUCTURE_TYPE_EVENT_CREATE_INFO};
    ok(vkCreateEvent(context.device.logical,&event_info,nullptr,&fault_event));
    { std::lock_guard lock(fault_mutex);
      fault_active=true; fault_release=fault_completed=false; fault_queries=fault_destroys=0; fault_fence=VK_NULL_HANDLE; }
    Ticket failed(31); bool failed_result=true; std::string failed_error; std::atomic<bool> owner_returned=false;
    std::thread failing_owner([&] { failed_result=prepare(failed,census,boundary,failed_error); owner_returned=true; });
    { std::unique_lock lock(fault_mutex); fault_changed.wait(lock,[] { return fault_queries>=4; });
      check(fault_destroys==0&&!fault_completed,"repeated fence errors retain fence/pool/buffer/memory"); }
    check(!failed.wait(absent,error)&&!absent&&failed.state()==TicketState::failed,"query error publishes failure without snapshot");
    check(error.find("vkGetFenceStatus")!=std::string::npos,"original query failure preserved");
    check(!owner_returned,"owner retains lifetime after publishing query failure");
    check(fault_fence!=VK_NULL_HANDLE&&__real_vkGetFenceStatus(context.device.logical,fault_fence)==VK_NOT_READY,
          "actual Vulkan submission still pending while error cleanup retains storage");
    ok(vkSetEvent(context.device.logical,fault_event)); // Only this releases actual GPU work.
    { std::lock_guard lock(fault_mutex); fault_release=true; } fault_changed.notify_all(); failing_owner.join();
    { std::lock_guard lock(fault_mutex);
      check(fault_completed&&fault_destroys==4,"four staging objects released only after real fence success");
      check(fault_queries>=4,"memory errors repeated across prepare and destructor"); fault_active=false; }
    check(!failed_result&&owner_returned&&!failed_error.empty(),"failed owner returns after safe actual retirement");
    vkDestroyEvent(context.device.logical,fault_event,nullptr); fault_event=VK_NULL_HANDLE;
    check(observe(*seal(context.device,resources,edges))==baseline,"readback remains exact after injected error retirement");
    auto empty=seal(context.device,{},{}); check(empty->resource_count()==0&&observe(*empty).resource_bytes==0,"initialized explicit empty distinct lifecycle");
    check(observe(*empty).digest!=baseline.digest,"empty backing does not create fake zero witness");
    std::cout << "rpcs3-vulkan-device: " << checks << " checks PASS; actual lavapipe bytes=" << bytes << "; native-menu profile NOT TESTED\n";
}
