#include "context.h"

namespace ef {
namespace {
std::vector<VkBufferImageCopy> packed_levels(const Texture &t,VkDeviceSize &bytes) {
    std::vector<VkBufferImageCopy> levels(t.mips);
    bytes=0;
    for (u32 i=0;i<t.mips;++i) {
        auto &level=levels[i];
        level.bufferOffset=bytes;
        level.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0,1};
        level.imageExtent={std::max(1u,t.width>>i),std::max(1u,t.height>>i),1};
        bytes+=image_bytes(t.format,level.imageExtent.width,level.imageExtent.height);
    }
    return levels;
}
}

// Runs outside the render thread. The system has to find and clear up to
// 85 MiB for one image, which would otherwise show as a long frame.
Texture::Parked Kernels::Impl::park_storage(VkDeviceSize bytes) const {
    Texture::Parked result;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size=bytes;
    info.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (!bytes || CreateBuffer(d,&info,nullptr,&result.buffer)!=VK_SUCCESS) return {};
    VkMemoryRequirements needs{};
    GetBufferMemoryRequirements(d,result.buffer,&needs);
    for (u32 i=0;i<properties.memoryTypeCount;++i) {
        const auto &type=properties.memoryTypes[i];
        if (!(needs.memoryTypeBits&(1u<<i)) || (type.propertyFlags&VK_MEMORY_PROPERTY_PROTECTED_BIT) ||
            (properties.memoryHeaps[type.heapIndex].flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)) continue;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize=needs.size;alloc.memoryTypeIndex=i;
        if (AllocateMemory(d,&alloc,nullptr,&result.memory)!=VK_SUCCESS) {result.memory={};continue;}
        if (BindBufferMemory(d,result.buffer,result.memory,0)==VK_SUCCESS) {
            result.bytes=needs.size;
            return result;
        }
        FreeMemory(d,result.memory,nullptr);
        result.memory={};
    }
    DestroyBuffer(d,result.buffer,nullptr);
    return {};
}

void Kernels::Impl::drop(Texture::Parked &storage) {
    if (storage.buffer) DestroyBuffer(d,storage.buffer,nullptr);
    if (storage.memory) FreeMemory(d,storage.memory,nullptr);
    storage={};
}

// Record into a pool of its own. The dispatch command buffer is reset for
// every private submission while this copy may still be running.
bool Kernels::Impl::copy_out(const Texture &t,VkBuffer target) {
    if (!parking.pool) {
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.queueFamilyIndex=family;
        if (CreateCommandPool(d,&ci,nullptr,&parking.pool)!=VK_SUCCESS) {parking.pool={};return false;}
    }
    if (!parking.cmd) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=parking.pool;ai.commandBufferCount=1;
        if (AllocateCommandBuffers(d,&ai,&parking.cmd)!=VK_SUCCESS) {parking.cmd={};return false;}
    }
    if (!parking.fence) {
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (CreateFence(d,&fi,nullptr,&parking.fence)!=VK_SUCCESS) {parking.fence={};return false;}
    }
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (ResetCommandPool(d,parking.pool,0)!=VK_SUCCESS || BeginCommandBuffer(parking.cmd,&info)!=VK_SUCCESS) return false;
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    CmdPipelineBarrier(parking.cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&barrier,0,nullptr,0,nullptr);
    VkDeviceSize bytes{};
    const auto levels=packed_levels(t,bytes);
    CmdCopyImageToBuffer(parking.cmd,t.image,VK_IMAGE_LAYOUT_GENERAL,target,u32(levels.size()),levels.data());
    if (EndCommandBuffer(parking.cmd)!=VK_SUCCESS || ResetFences(d,1,&parking.fence)!=VK_SUCCESS) return false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1;submit.pCommandBuffers=&parking.cmd;
    if (QueueSubmit(queue,1,&submit,parking.fence)!=VK_SUCCESS) {lost=true;return false;}
    return true;
}

// At most one image moves at a time and nothing here waits. A use of the
// image at any point keeps it on the card and drops the copy.
void Kernels::Impl::advance_parking() {
    if (lost) return;
    if (parking.storage.valid()) {
        if (parking.storage.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
        try {parking.target=parking.storage.get();} catch (...) {parking.target={};}
        const auto t=parking.image.lock();
        if (!parking.target.buffer) composed.postpone();
        if (!parking.target.buffer || !t || t->leased() || t->lastSampleMs!=parking.sampledMs ||
            !copy_out(*t,parking.target.buffer)) {
            if (!lost) drop(parking.target);
            return;
        }
        parking.lease=Texture::lease(t);
        return;
    }
    if (parking.lease) {
        const auto status=GetFenceStatus(d,parking.fence);
        if (status==VK_NOT_READY) return;
        if (status!=VK_SUCCESS) {lost=true;return;}
        parking.lease.reset();
        if (const auto t=parking.image.lock(); t && !t->leased() && t->lastSampleMs==parking.sampledMs) {
            t->release_image();
            t->parked=std::exchange(parking.target,{});
            t->destroyBuffer=DestroyBuffer;
            ++composed.parks;
        } else drop(parking.target);
    }
    if (const auto t=composed.next(frameMs)) {
        VkDeviceSize bytes{};
        packed_levels(*t,bytes);
        parking.image=t;
        parking.sampledMs=t->lastSampleMs;
        try {parking.storage=std::async(std::launch::async,[this,bytes]{return park_storage(bytes);});}
        catch (const std::system_error &) {composed.postpone();}
    }
}

void Kernels::Impl::stop_parking() {
    if (parking.storage.valid()) try {parking.target=parking.storage.get();} catch (...) {}
    if (parking.lease) WaitForFences(d,1,&parking.fence,VK_TRUE,UINT64_MAX);
    parking.lease.reset();
    drop(parking.target);
    if (parking.fence) DestroyFence(d,parking.fence,nullptr);
    if (parking.pool) DestroyCommandPool(d,parking.pool,nullptr);
    parking={};
}

bool Kernels::Impl::restore(Texture &t) {
    const auto start=Clock::now();
    if (!t.parked.buffer || !create_image(t,true) || !begin()) {t.release_image();return false;}
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image=t.image;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,t.mips,0,1};
    barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    VkMemoryBarrier saved{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    saved.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    saved.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&saved,0,nullptr,1,&barrier);
    VkDeviceSize bytes{};
    const auto levels=packed_levels(t,bytes);
    CmdCopyBufferToImage(cmd,t.parked.buffer,t.image,barrier.newLayout,u32(levels.size()),levels.data());
    barrier.oldLayout=barrier.newLayout;
    barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    // A failed submission marks the queue lost. Keep the saved pixels then.
    if (!finish(stats.imageWaitNs)) return false;
    t.release_parked();
    t.changedMs=frameMs;
    const auto ns=elapsed(start);
    ++composed.restores;
    composed.restoreNs+=ns;
    composed.longestRestoreNs=std::max(composed.longestRestoreNs,ns);
    return true;
}
} // namespace ef
