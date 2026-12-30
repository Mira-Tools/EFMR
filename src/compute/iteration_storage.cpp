#include "context.h"

namespace ef {
// One private compute submission is live at a time. Only the initial
// inputs cross to device memory and the final output ranges return.
void Kernels::Impl::release_iterations() {
    if (local.buffer) DestroyBuffer(d,local.buffer,nullptr);
    if (local.memory) FreeMemory(d,local.memory,nullptr);
    local={};
}

bool Kernels::Impl::reserve_iterations(VkDeviceSize bytes) {
    constexpr VkDeviceSize limit=64ull<<20;
    if (!allowLocal || bytes<(64u<<10) || bytes>limit) return false;
    if (bytes<=local.capacity) return true;
    release_iterations();
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size=(bytes+65535)&~VkDeviceSize(65535);
    info.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buffer{};
    if (CreateBuffer(d,&info,nullptr,&buffer)!=VK_SUCCESS) return false;
    VkMemoryRequirements needs{};
    GetBufferMemoryRequirements(d,buffer,&needs);
    if (needs.size<=limit) for (u32 i=0;i<properties.memoryTypeCount;++i) {
        auto flags=properties.memoryTypes[i].propertyFlags;
        if (!(needs.memoryTypeBits&(1u<<i)) || !(flags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ||
            (flags&(VK_MEMORY_PROPERTY_PROTECTED_BIT|VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))) continue;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize=needs.size;alloc.memoryTypeIndex=i;
        VkDeviceMemory memory{};
        if (AllocateMemory(d,&alloc,nullptr,&memory)!=VK_SUCCESS) continue;
        if (BindBufferMemory(d,buffer,memory,0)==VK_SUCCESS) {
            local.buffer=buffer;local.memory=memory;local.capacity=info.size;
            return true;
        }
        FreeMemory(d,memory,nullptr);
    }
    DestroyBuffer(d,buffer,nullptr);
    return false;
}

// Large clothing and shape passes repeatedly access scattered positions.
// Use the same private buffer as alternating passes. Keep host scratch and
// the original descriptors if staging would outweigh the work or fail.
void Kernels::Impl::stage_large_output(const Kernel &k,const Compute &cs,std::span<VkDescriptorBufferInfo> infos,
                                        VkDeviceSize bytes) {
    if (!allowLocal || !k.slots.replayable || bytes>(32u<<20) || cs.iterations.count ||
        cs.groups[0]<1024 || cs.groups[1]!=1 || cs.groups[2]!=1 || infos.size()!=k.slots.bindings.size()) return;
    VkBufferCopy output{};
    for (size_t i=0;i<infos.size();++i) {
        const auto &r=k.slots.bindings[i];
        // Replayable interfaces contain only uniform and storage buffers.
        if (r.descriptors!=1) return;
        if (r.binding<192) continue;
        const auto &info=infos[i];
        if (info.buffer!=scratch || info.range%4 || info.offset>bytes || info.range>bytes-info.offset) return;
        output={info.offset,info.offset,info.range};
    }
    if (!output.size || !reserve_iterations(bytes)) return;
    local.bytes=bytes;
    local.outputs[0]=output;
    for (auto &info:infos) if (info.buffer==scratch) info.buffer=local.buffer;
}

void Kernels::Impl::transfer_local(bool upload,u32 outputs) {
    constexpr auto shader=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    constexpr auto transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    if (upload) {
        local.usedMs=frameMs;
        VkBufferCopy region{0,0,local.bytes};
        CmdCopyBuffer(cmd,scratch,local.buffer,1,&region);
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_UNIFORM_READ_BIT|VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
        CmdPipelineBarrier(cmd,transfer,shader,0,1,&barrier,0,nullptr,0,nullptr);
    } else {
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        CmdPipelineBarrier(cmd,shader,transfer,0,1,&barrier,0,nullptr,0,nullptr);
        CmdCopyBuffer(cmd,local.buffer,scratch,outputs,local.outputs);
        if (outputs==2) ++stats.localBatches;
        else {
            ++stats.localSingles;
            stats.localSingleBytes+=local.bytes;
        }
    }
}
}
