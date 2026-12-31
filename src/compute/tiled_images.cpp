#include "tiled_images.h"
#include "kernels.h"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>

namespace ef {
namespace {
struct Layout {u32 unit,texels;}; // bytes of one element and its edge in texels
Layout element(VkFormat format) {
    const auto unit=u32(image_bytes(format,1,1));
    return {unit,image_bytes(format,4,4)==unit?4u:1u};
}

struct Window {
    const unsigned char *data;
    size_t pitch,row;
    u32 rows;
    // A hash only narrows the search. Every shared block is compared.
    std::pair<uint64_t,bool> scan() const {
        constexpr uint64_t prime=0x9e3779b97f4a7c15ull;
        uint64_t lane[4]{1,2,3,4},any=0;
        for (u32 y=0;y<rows;++y) {
            const auto *p=data+y*pitch;
            for (size_t x=0;x<row;x+=32) {
                uint64_t word[4];
                std::memcpy(word,p+x,32);
                for (unsigned i=0;i<4;++i) {
                    any|=word[i];
                    lane[i]=(lane[i]^word[i])*prime;
                    lane[i]^=lane[i]>>29;
                }
            }
        }
        uint64_t hash=0;
        for (auto v:lane) hash=(hash^v)*prime;
        return {hash^(hash>>32),any==0};
    }
    bool equals(const Window &b) const {
        for (u32 y=0;y<rows;++y) if (std::memcmp(data+y*pitch,b.data+y*b.pitch,row)) return false;
        return true;
    }
};

std::vector<VkBufferImageCopy> packed(VkFormat format,u32 width,u32 height,u32 mips,VkDeviceSize &bytes) {
    std::vector<VkBufferImageCopy> levels(mips);
    bytes=0;
    for (u32 i=0;i<mips;++i) {
        auto &level=levels[i];
        level.bufferOffset=bytes;
        level.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0,1};
        level.imageExtent={std::max(1u,width>>i),std::max(1u,height>>i),1};
        bytes+=(image_bytes(format,level.imageExtent.width,level.imageExtent.height)+15)&~size_t(15);
    }
    return levels;
}
}

std::optional<BlockPlan> plan_blocks(VkFormat format,VkExtent3D shape,std::span<const VkBufferImageCopy> levels,
                                     std::span<const unsigned char> pixels) {
    const auto [unit,texels]=element(format);
    if (!unit || !shape.width || !shape.height || shape.depth!=1 || shape.width%texels || shape.height%texels) return {};
    const size_t row=size_t(shape.width/texels)*unit;
    const u32 rows=shape.height/texels;
    if (row*rows!=BlockPlan::block || row%32) return {};
    BlockPlan plan;
    struct Stored {Window window;VkDeviceSize offset;};
    std::unordered_map<uint64_t,Stored> known;
    for (const auto &level:levels) {
        const auto width=level.imageExtent.width,height=level.imageExtent.height;
        if (width%shape.width || height%shape.height) return {};
        const size_t pitch=size_t(width/texels)*unit;
        if (level.bufferOffset>pixels.size() || pitch*(height/texels)>pixels.size()-level.bufferOffset) return {};
        for (u32 y=0;y<height;y+=shape.height) {
            // Neighbouring new blocks form one binding and one copy.
            bool run=false;
            for (u32 x=0;x<width;x+=shape.width) {
                ++plan.blocks;
                const VkDeviceSize at=level.bufferOffset+size_t(y/texels)*pitch+size_t(x/texels)*unit;
                const Window window{pixels.data()+at,pitch,row,rows};
                const auto [hash,empty]=window.scan();
                if (empty) {run=false;continue;}
                VkSparseImageMemoryBind bind{};
                bind.subresource={VK_IMAGE_ASPECT_COLOR_BIT,level.imageSubresource.mipLevel,0};
                bind.offset={int32_t(x),int32_t(y),0};
                bind.extent=shape;
                const auto it=known.find(hash);
                if (it!=known.end() && it->second.window.equals(window)) {
                    bind.memoryOffset=it->second.offset;
                    plan.binds.push_back(bind);
                    run=false;
                    continue;
                }
                const auto offset=plan.stored++*BlockPlan::block;
                if (it==known.end()) known.emplace(hash,Stored{window,offset});
                if (run) {
                    plan.binds.back().extent.width+=shape.width;
                    plan.copies.back().imageExtent.width+=shape.width;
                    continue;
                }
                bind.memoryOffset=offset;
                plan.binds.push_back(bind);
                VkBufferImageCopy copy{};
                copy.bufferOffset=at;
                copy.bufferRowLength=width;
                copy.imageSubresource=level.imageSubresource;
                copy.imageOffset=bind.offset;
                copy.imageExtent=shape;
                plan.copies.push_back(copy);
                run=true;
            }
        }
    }
    return plan;
}

std::shared_ptr<TiledImages> TiledImages::start(VkDevice device,const VkPhysicalDeviceMemoryProperties &memory,
        const ComputeQueue &info,PFN_vkGetDeviceProcAddr get) {
    if (!info.sparse || info.background==UINT32_MAX || !get) return {};
    auto t=std::make_shared<TiledImages>();
#define GET(fn) t->fn=reinterpret_cast<PFN_vk##fn>(get(device,"vk" #fn)); if (!t->fn) return {};
    EF_TILED_API(GET)
#undef GET
    t->d=device;t->properties=memory;t->families=info.families;
    t->GetDeviceQueue(device,info.family,info.background,&t->queue);
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    ci.queueFamilyIndex=info.family;
    if (!t->queue || t->CreateCommandPool(device,&ci,nullptr,&t->pool)!=VK_SUCCESS) {t->pool={};return {};}
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool=t->pool;ai.commandBufferCount=1;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (t->AllocateCommandBuffers(device,&ai,&t->cmd)!=VK_SUCCESS) return {};
    if (t->CreateFence(device,&fi,nullptr,&t->fence)!=VK_SUCCESS) {t->fence={};return {};}
    return t;
}

TiledImages::~TiledImages() {stop();}

void TiledImages::stop() {
    if (worker.joinable()) {
        {
            std::lock_guard lock(guard);
            stopping=true;
        }
        wake.notify_one();
        worker.join();
    }
    std::vector<ImageStorage> rest;
    {
        std::lock_guard lock(guard);
        stopping=true;
        rest.swap(bin);
    }
    for (auto &storage:rest) storage.destroy();
    if (job) {
        job->result.destroy();
        job.reset();
    }
    state=State::Idle;
    if (!d) return;
    release_staging();
    if (fence) DestroyFence(d,std::exchange(fence,{}),nullptr);
    if (pool) DestroyCommandPool(d,std::exchange(pool,{}),nullptr);
}

void TiledImages::add(const std::shared_ptr<Texture> &t) {
    // Without a large Mod image there is nothing to wait for.
    if (!worker.joinable()) {
        if (stopping) return;
        try {worker=std::thread(&TiledImages::loop,this);}
        catch (const std::system_error &) {stopping=true;return;}
    }
    t->bin=weak_from_this();
    t->shareable=true;
    images.push_back(t);
}

void TiledImages::discard(ImageStorage &&storage) {
    {
        std::lock_guard lock(guard);
        if (!stopping) {
            bin.push_back(std::exchange(storage,{}));
            wake.notify_one();
            return;
        }
    }
    storage.destroy();
}

TiledImages::Totals TiledImages::totals() const {
    Totals result;
    for (const auto &item:images) if (const auto t=item.lock(); t && t->tiled) {
        ++result.images;
        result.saved+=t->full-t->allocation;
    }
    return result;
}

uint64_t TiledImages::advance(uint64_t now) {
    if (images.empty() && state==State::Idle) return 0;
    uint64_t released=0;
    {
        std::lock_guard lock(guard);
        if (state==State::Queued || state==State::Running) return 0;
    }
    if (state==State::Done) {
        const auto t=std::move(job->lease);
        auto &texture=*t;
        workerNs+=job->ns;
        texture.settled=true;
        if (job->result.image) {
            ++moved;
            if (texture.cached) released=texture.allocation-job->bytes;
            texture.adopt(std::exchange(job->result,{}),job->bytes);
        }
        job.reset();
        state=State::Idle;
        next=now+50;
        return released;
    }
    if (now<next) return 0;
    next=now+100;
    const bool quiet=now>=active && now-active>=quietMs;
    std::shared_ptr<Texture> best;
    std::erase_if(images,[&](const auto &item) {
        auto t=item.lock();
        if (!t) return true;
        if (!t->settled && t->resident() && now>=t->changedMs && now-t->changedMs>=(quiet?settleMs:patienceMs) &&
            (!best || t->allocation>best->allocation)) best=std::move(t);
        return false;
    });
    if (!best) return 0;
    Job work;
    work.source=best->storage_handles();
    work.format=best->format;work.components=best->components;
    work.width=best->width;work.height=best->height;work.mips=best->mips;
    work.allocation=best->allocation;
    work.lease=Texture::lease(best);
    job=std::move(work);
    {
        std::lock_guard lock(guard);
        state=State::Queued;
    }
    wake.notify_one();
    return 0;
}

void TiledImages::loop() {
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    std::unique_lock lock(guard);
    while (!stopping) {
        if (!bin.empty()) {
            auto old=std::move(bin);
            bin.clear();
            lock.unlock();
            for (auto &storage:old) destroy(storage);
            lock.lock();
            continue;
        }
        if (state==State::Queued) {
            state=State::Running;
            lock.unlock();
            try {convert(*job);} catch (...) {job->result.destroy();}
            lock.lock();
            state=State::Done;
            continue;
        }
        // The staging buffer is as large as the image. Do not keep it past a burst.
        const auto ready=[this]{return stopping || !bin.empty() || state==State::Queued;};
        if (!staging) wake.wait(lock,ready);
        else if (!wake.wait_for(lock,std::chrono::seconds(2),ready)) {
            lock.unlock();
            release_staging();
            lock.lock();
        }
    }
}

void TiledImages::convert(Job &work) {
    const auto start=std::chrono::steady_clock::now();
    VkDeviceSize bytes{};
    const auto levels=packed(work.format,work.width,work.height,work.mips,bytes);
    bool ok=!lost && bytes && reserve(bytes) && begin();
    if (ok) {
        // Every earlier write was fenced on the private queue before this
        // image was queued. Nothing writes to it while it is leased.
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        CmdCopyImageToBuffer(cmd,work.source.image,VK_IMAGE_LAYOUT_GENERAL,staging,u32(levels.size()),levels.data());
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        ok=finish();
    }
    if (ok && !build(work,levels,bytes)) destroy(work.result);
    work.ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
}

bool TiledImages::build(Job &work,std::span<const VkBufferImageCopy> levels,VkDeviceSize bytes) {
    auto &t=work.result;
    t.device=d;t.destroyImage=DestroyImage;t.destroyView=DestroyImageView;t.freeMemory=FreeMemory;
    const auto paired=paired_format(work.format);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags=VK_IMAGE_CREATE_SPARSE_BINDING_BIT|VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT|VK_IMAGE_CREATE_SPARSE_ALIASED_BIT;
    if (paired!=VK_FORMAT_UNDEFINED) ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    ci.imageType=VK_IMAGE_TYPE_2D;ci.extent={work.width,work.height,1};
    ci.format=work.format;ci.arrayLayers=1;ci.mipLevels=work.mips;ci.samples=VK_SAMPLE_COUNT_1_BIT;
    // A script write copies the image into ordinary storage first.
    ci.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (families.size()>1) {
        ci.sharingMode=VK_SHARING_MODE_CONCURRENT;
        ci.queueFamilyIndexCount=u32(families.size());
        ci.pQueueFamilyIndices=families.data();
    }
    if (CreateImage(d,&ci,nullptr,&t.image)!=VK_SUCCESS) {t.image={};return false;}
    VkMemoryRequirements needs{};
    GetImageMemoryRequirements(d,t.image,&needs);
    u32 count=0;
    GetImageSparseMemoryRequirements(d,t.image,&count,nullptr);
    if (count!=1) return false;
    VkSparseImageMemoryRequirements sparse{};
    GetImageSparseMemoryRequirements(d,t.image,&count,&sparse);
    if (count!=1 || needs.alignment!=BlockPlan::block || (sparse.formatProperties.aspectMask&VK_IMAGE_ASPECT_COLOR_BIT)==0) return false;
    // Levels smaller than a block share one tail, which is always stored.
    const auto split=std::min(work.mips,sparse.imageMipTailFirstLod);
    const VkDeviceSize tail=split<work.mips?sparse.imageMipTailSize:0;
    if (!split) return false;
    const auto plan=plan_blocks(work.format,sparse.formatProperties.imageGranularity,levels.first(split),{mapped,size_t(bytes)});
    if (!plan) return false;
    const auto size=plan->bytes()+tail;
    if (size>work.allocation/4*3) return false;
    if (size) {
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=size;
        for (u32 i=0;i<properties.memoryTypeCount && !t.memory;++i) if ((needs.memoryTypeBits&(1u<<i)) &&
            (properties.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            ai.memoryTypeIndex=i;
            if (AllocateMemory(d,&ai,nullptr,&t.memory)!=VK_SUCCESS) t.memory={};
        }
        if (!t.memory) return false;
    }
    auto binds=plan->binds;
    for (auto &bind:binds) bind.memory=t.memory;
    const VkSparseMemoryBind tailBind{sparse.imageMipTailOffset,tail,t.memory,plan->bytes(),0};
    const VkSparseImageMemoryBindInfo blocks{t.image,u32(binds.size()),binds.data()};
    const VkSparseImageOpaqueMemoryBindInfo opaque{t.image,1,&tailBind};
    VkBindSparseInfo info{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO};
    if (!binds.empty()) {info.imageBindCount=1;info.pImageBinds=&blocks;}
    if (tail) {info.imageOpaqueBindCount=1;info.pImageOpaqueBinds=&opaque;}
    if (info.imageBindCount || info.imageOpaqueBindCount) {
        if (ResetFences(d,1,&fence)!=VK_SUCCESS || !wait(QueueBindSparse(queue,1,&info,fence))) return false;
        t.tiled=split;
        t.extent={work.width,work.height};
    }
    if (!begin()) return false;
    transition(t.image,work.mips,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT);
    auto copies=plan->copies;
    copies.insert(copies.end(),levels.begin()+split,levels.end());
    if (!copies.empty()) CmdCopyBufferToImage(cmd,staging,t.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,u32(copies.size()),copies.data());
    transition(t.image,work.mips,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,
        VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT);
    if (!finish()) return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image=t.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=work.format;vi.components=work.components;
    vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,work.mips,0,1};
    if (CreateImageView(d,&vi,nullptr,&t.view)!=VK_SUCCESS) {t.view={};return false;}
    if (!t.tiled) {t.tiled=split;t.extent={work.width,work.height};}
    work.bytes=size;
    return true;
}

bool TiledImages::reserve(VkDeviceSize bytes) {
    if (bytes<=capacity) return true;
    release_staging();
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size=bytes;
    bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (CreateBuffer(d,&bi,nullptr,&staging)!=VK_SUCCESS) {staging={};return false;}
    VkMemoryRequirements needs{};
    GetBufferMemoryRequirements(d,staging,&needs);
    // The worker reads every texel. Uncached memory would take far longer.
    constexpr auto wanted=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    for (u32 i=0;i<properties.memoryTypeCount;++i) {
        if (!(needs.memoryTypeBits&(1u<<i)) || (properties.memoryTypes[i].propertyFlags&wanted)!=wanted) continue;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=needs.size;ai.memoryTypeIndex=i;
        if (AllocateMemory(d,&ai,nullptr,&stagingMemory)!=VK_SUCCESS) {stagingMemory={};continue;}
        void *ptr{};
        if (BindBufferMemory(d,staging,stagingMemory,0)==VK_SUCCESS &&
            MapMemory(d,stagingMemory,0,VK_WHOLE_SIZE,0,&ptr)==VK_SUCCESS) {
            mapped=static_cast<unsigned char *>(ptr);
            capacity=bytes;
            return true;
        }
        break;
    }
    release_staging();
    return false;
}

void TiledImages::release_staging() {
    if (staging) DestroyBuffer(d,std::exchange(staging,{}),nullptr);
    if (stagingMemory) FreeMemory(d,std::exchange(stagingMemory,{}),nullptr);
    mapped=nullptr;
    capacity=0;
}

bool TiledImages::begin() {
    if (lost || ResetCommandPool(d,pool,0)!=VK_SUCCESS) return false;
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    return BeginCommandBuffer(cmd,&info)==VK_SUCCESS;
}

bool TiledImages::finish() {
    if (EndCommandBuffer(cmd)!=VK_SUCCESS || ResetFences(d,1,&fence)!=VK_SUCCESS) return false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;
    return wait(QueueSubmit(queue,1,&submit,fence));
}

bool TiledImages::wait(VkResult submitted) {
    if (submitted==VK_SUCCESS && WaitForFences(d,1,&fence,VK_TRUE,UINT64_MAX)==VK_SUCCESS) return true;
    lost=true;
    return false;
}

void TiledImages::transition(VkImage image,u32 mips,VkImageLayout from,VkImageLayout to,VkAccessFlags before,VkAccessFlags after) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image=image;
    barrier.oldLayout=from;barrier.newLayout=to;
    barrier.srcAccessMask=before;barrier.dstAccessMask=after;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,mips,0,1};
    CmdPipelineBarrier(cmd,before?VK_PIPELINE_STAGE_ALL_COMMANDS_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
}

// Destroying an image whose blocks are still bound holds up submissions on
// every other queue for several milliseconds. Unbind them on this queue first.
void TiledImages::destroy(ImageStorage &storage) {
    if (storage.tiled && storage.memory && !lost) {
        std::vector<VkSparseImageMemoryBind> levels(storage.tiled);
        for (u32 i=0;i<storage.tiled;++i) {
            levels[i].subresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0};
            levels[i].extent={std::max(1u,storage.extent.width>>i),std::max(1u,storage.extent.height>>i),1};
        }
        const VkSparseImageMemoryBindInfo blocks{storage.image,u32(levels.size()),levels.data()};
        VkBindSparseInfo info{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO};
        info.imageBindCount=1;info.pImageBinds=&blocks;
        if (ResetFences(d,1,&fence)==VK_SUCCESS) wait(QueueBindSparse(queue,1,&info,fence));
    }
    storage.destroy();
}
} // namespace ef
