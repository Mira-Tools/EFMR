#include "context.h"
#include <utility>
#include <algorithm>
#include <windows.h>

namespace ef {
// Ask the game device for one unused queue so render passes never have to
// be interrupted for a compute dispatch. The game's queue indices stay put.
bool ComputeQueue::reserve(VkPhysicalDevice gpu,VkDeviceCreateInfo &ci,
                           PFN_vkGetPhysicalDeviceQueueFamilyProperties get,bool preferGraphics) {
    if (!get || !ci.queueCreateInfoCount) return false;
    u32 n=0;
    get(gpu,&n,nullptr);
    std::vector<VkQueueFamilyProperties> props(n);
    get(gpu,&n,props.data());
    infos.assign(ci.pQueueCreateInfos,ci.pQueueCreateInfos+ci.queueCreateInfoCount);
    for (unsigned pass=preferGraphics?0:1;pass<3;++pass) for (u32 i=0;i<n;++i) {
        const bool graphics=(props[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)!=0;
        if (!(props[i].queueFlags&VK_QUEUE_COMPUTE_BIT) || (pass==1 && graphics) || (!pass && !graphics)) continue;
        auto it=std::find_if(infos.begin(),infos.end(),[&](auto &x){return x.queueFamilyIndex==i;});
        if (!pass && it==infos.end()) continue;
        if (it==infos.end()) {
            infos.push_back({VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO});
            it=infos.end()-1;
            it->queueFamilyIndex=i;
        }
        if (it->flags || it->pNext || it->queueCount>=props[i].queueCount) continue;
        if (it->queueCount) priorities.assign(it->pQueuePriorities,it->pQueuePriorities+it->queueCount);
        priorities.push_back(.5f);
        index=it->queueCount++;
        family=i;
        if ((props[i].queueFlags&VK_QUEUE_SPARSE_BINDING_BIT) && it->queueCount<props[i].queueCount) {
            priorities.push_back(.25f);
            background=it->queueCount++;
        }
        timestampBits=props[i].timestampValidBits;
        it->pQueuePriorities=priorities.data();
        ci.queueCreateInfoCount=u32(infos.size());
        ci.pQueueCreateInfos=infos.data();
        for (auto &q:infos) families.push_back(q.queueFamilyIndex);
        return true;
    }
    return false;
}

void Kernels::Impl::clear_cache(bool reloading) {
    cancel_prewarm();
    if (reloading) imageHints.reset();
    recent.reset();
    if (reloading) files.reload();
    else files.clear();
    for (auto &input:sparseInputs) release_sparse(input);
    sparseInputs.clear();
    release_iterations();
    paths.clear();
    reported.clear();
    // The worker has stopped and the render thread owns the registry.
    // Keep successful device pipelines for one more load. Paths and data
    // are always re-resolved, including every transitive shader include.
    for (auto it=programs.begin();it!=programs.end();) {
        auto &k=it->second;
        if (reloading && k.current && k.pipeline && k.error.empty()) {
            k.current=false;
            ++it;
            continue;
        }
        if (k.pipeline) DestroyPipeline(d,k.pipeline,nullptr);
        if (k.layout) DestroyPipelineLayout(d,k.layout,nullptr);
        if (k.pool) DestroyDescriptorPool(d,k.pool,nullptr);
        if (k.reversePool) DestroyDescriptorPool(d,k.reversePool,nullptr);
        if (k.descriptors) DestroyDescriptorSetLayout(d,k.descriptors,nullptr);
        it=programs.erase(it);
    }
    for (auto &[path,input]:staticInputs) release_input(input);
    staticInputs.clear();
}
Kernels::Impl::~Impl() {
    if (!d) return;
    cancel_prewarm();
    stop_videos();
    stop_parking();
    if (tiles) tiles->stop();
    if (sampler) DestroySampler(d,sampler,nullptr);
    blank={};blankUint={};blankSint={};discard={};
    if (pool) DestroyCommandPool(d,pool,nullptr);
    if (fence) DestroyFence(d,fence,nullptr);
    if (timestamps) destroyQueries(d,timestamps,nullptr);
    clear_cache();clear_buffer();
}

void Kernels::Impl::setup_timestamps(PFN_vkGetDeviceProcAddr get,const ComputeQueue &info) {
    if (!info.timestampBits || info.timestampBits>64 || !(info.timestampPeriod>0)) return;
    auto create=reinterpret_cast<PFN_vkCreateQueryPool>(get(d,"vkCreateQueryPool"));
    destroyQueries=reinterpret_cast<PFN_vkDestroyQueryPool>(get(d,"vkDestroyQueryPool"));
    resetQueries=reinterpret_cast<PFN_vkCmdResetQueryPool>(get(d,"vkCmdResetQueryPool"));
    stamp=reinterpret_cast<PFN_vkCmdWriteTimestamp>(get(d,"vkCmdWriteTimestamp"));
    queryResults=reinterpret_cast<PFN_vkGetQueryPoolResults>(get(d,"vkGetQueryPoolResults"));
    if (!create || !destroyQueries || !resetQueries || !stamp || !queryResults) return;
    VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    ci.queryType=VK_QUERY_TYPE_TIMESTAMP;ci.queryCount=2;
    if (create(d,&ci,nullptr,&timestamps)!=VK_SUCCESS) {timestamps={};return;}
    timestampMask=UINT64_MAX>>(64-info.timestampBits);
    nsPerTick=info.timestampPeriod;
}

// System memory that idle images may take. Leave enough physical memory and
// commit for the game itself and for whatever else is running.
static uint64_t spare_memory() {
    constexpr uint64_t GiB=1ull<<30;
    MEMORYSTATUSEX status{sizeof(status)};
    if (!GlobalMemoryStatusEx(&status)) return 0;
    const auto over=[](uint64_t available,uint64_t keep){return available>keep?available-keep:0;};
    return std::min(over(status.ullAvailPhys,4*GiB),over(status.ullAvailPageFile,2*GiB));
}

Kernels::Kernels()=default;
Kernels::~Kernels()=default;
void Kernels::stop() {context.reset();}
void Kernels::reload() {if(context) context->clear_cache(true);}
void Kernels::prewarm(std::vector<std::filesystem::path> files,
                      const std::function<std::filesystem::path(uint64_t)> &imagePath) {
    if (context) {
        if (imagePath) context->imageHints.resolve(imagePath);
        try {context->warm(std::move(files));}
        catch (const std::system_error &) { *context->log<<"Compiling shaders on first use"<<std::endl; }
    }
}
void Kernels::finish_prewarm() {
    if (context && context->worker.joinable()) context->worker.join();
}
void Kernels::advance_images(uint64_t ms) {
    if (!context) return;
    context->frameMs=ms;
    context->files.frame(ms);
    if (context->tiles) context->files.bytes-=context->tiles->advance(ms);
    context->advance_parking();
    context->advance_videos();
}
void Kernels::image_budget(uint64_t usage,uint64_t budget,uint64_t capacity) {
    if (!context) return;
    context->imageHints.expire();
    context->files.budget(usage,budget,capacity);
    context->composed.budget(context->frameMs,usage,budget,context->files.pending(),spare_memory());
    context->allowLocal=!budget || (usage<budget && budget-usage>std::min<uint64_t>(budget/10,1ull<<30));
    // Infrequent wardrobe changes can leave tens of MiB unused for
    // minutes. Keep the buffer for a burst and drop it on pressure or idle.
    if (!context->allowLocal || (context->local.buffer && context->frameMs>=context->local.usedMs &&
        context->frameMs-context->local.usedMs>=5000)) context->release_iterations();
}
const ComputeStats *Kernels::current_stats() const {
    return context?&context->stats:nullptr;
}
ComputeStats Kernels::take_stats() {
    if (!context) return {};
    auto result=std::exchange(context->stats,ComputeStats{});
    result.localCapacity=context->local.capacity;
    auto &files=context->files;
    result.fileBytes=files.bytes;
    result.peakFileBytes=files.peak;
    result.fileShares=std::exchange(files.shared,0ull);
    result.reusedImages=std::exchange(files.revalidated,0ull);
    result.changedImages=std::exchange(files.invalidated,0ull);
    result.evictedFiles=std::exchange(files.evicted,0ull);
    result.evictedBytes=std::exchange(files.freed,0ull);
    auto &composed=context->composed;
    const auto images=composed.totals();
    result.composedBytes=images.bytes;
    result.composedImages=images.images;
    result.parkedBytes=images.parkedBytes;
    result.parkedImages=images.parked;
    result.parks=std::exchange(composed.parks,0ull);
    result.restores=std::exchange(composed.restores,0ull);
    result.restoreNs=std::exchange(composed.restoreNs,0ull);
    result.longestRestoreNs=std::exchange(composed.longestRestoreNs,0ull);
    if (auto &tiles=context->tiles) {
        const auto totals=tiles->totals();
        result.tiledImages=totals.images;
        result.tiledSaved=totals.saved;
        result.tileMoves=std::exchange(tiles->moved,0ull);
        result.tileNs=std::exchange(tiles->workerNs,0ull);
    }
    context->count_videos(result);
    result.precompiled=context->precompiled.exchange(0);
    result.moduleHits=context->modules.take_hits();
    result.reloadHits=context->reloadHits.exchange(0);
    result.backgroundNs=context->backgroundNs.exchange(0);
    return result;
}
void Kernels::start(VkDevice device,const VkPhysicalDeviceMemoryProperties &memory,const ComputeQueue &queue,
        PFN_vkGetDeviceProcAddr get,std::ostream &log,
        const std::filesystem::path &cacheRoot,VkPipelineCache cache) {
    stop();
    if (queue.family==UINT32_MAX || !get) return;
    auto p=std::make_unique<Impl>();
#define GET(fn) p->fn=reinterpret_cast<PFN_vk##fn>(get(device,"vk" #fn)); if (!p->fn) return;
    EF_COMPUTE_API(GET)
#undef GET
    p->d=device;p->properties=memory;p->log=&log;p->families=queue.families;p->family=queue.family;
    p->GetDeviceQueue(device,queue.family,queue.index,&p->queue);
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    ci.queueFamilyIndex=queue.family;
    if (p->CreateCommandPool(device,&ci,nullptr,&p->pool)!=VK_SUCCESS) return;
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandBufferCount=1;ai.commandPool=p->pool;
    if (p->AllocateCommandBuffers(device,&ai,&p->cmd)!=VK_SUCCESS) return;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (p->CreateFence(device,&fi,nullptr,&p->fence)!=VK_SUCCESS) return;
    p->setup_timestamps(get,queue);
    p->modules.open(cacheRoot);
    p->imageHints.open(cacheRoot);
    p->pipelineCache=cache;
    p->tiles=TiledImages::start(device,memory,queue,get);
    context=std::move(p);
}
bool Kernels::execute(const std::filesystem::path &path,Compute &cs) {
    return context && context->dispatch(path,cs);
}
std::shared_ptr<Texture> Kernels::image(const View &source,u32 limit) {
    return context && source.data?context->ensure_image(source.data,false,limit):nullptr;
}
} // namespace ef
