#pragma once
#include "efmi/resources.h"
#include <vulkan/vulkan.h>

namespace ef {
struct ComputeQueue {
    u32 family=UINT32_MAX, index=0;
    std::vector<VkDeviceQueueCreateInfo> infos;
    std::vector<float> priorities;
    std::vector<u32> families;
    u32 timestampBits{};
    float timestampPeriod{};
    // A second queue of the same family for work that must not delay a
    // dispatch. The caller sets sparse once the device was created with it.
    u32 background=UINT32_MAX;
    bool sparse{};
    bool reserve(VkPhysicalDevice gpu, VkDeviceCreateInfo &create, PFN_vkGetPhysicalDeviceQueueFamilyProperties properties,
                 bool preferGraphics=false);
};
// CPU wall time, including the wait for the private queue. Image staging
// uses that same queue but can also happen outside a compute dispatch.
struct ComputeStats {
    uint64_t cpuHead{},gpuHead{};
    uint64_t cpuWeighted{},gpuWeighted{};
    uint64_t cpuShape{},gpuShape{},zeroShape{};
    uint64_t small{},dispatches{},images{},repacked{},submitNs{},waitNs{},imageWaitNs{},readbackNs{},readbackBytes{};
    uint64_t staticUploads{},staticHits{},staticBytesSaved{};
    uint64_t sparseUploads{},sparseHits{},sparseBytesSaved{};
    uint64_t inputBytes{},trimmedBytes{},replays{},comparisons{};
    uint64_t directReplays{},replayBytes{};
    uint64_t batches{},mergedDispatches{},localBatches{};
    uint64_t samples{},sampledWaitNs{};
    uint64_t compiled{},shared{},compileNs{},pipelineNs{},decodeNs{},decoded{},reducedImages{};
    uint64_t precompiled{},backgroundNs{},firstUseNs{},reloadHits{},moduleHits{};
    uint64_t fileBytes{},peakFileBytes{},fileShares{},evictedFiles{},evictedBytes{};
    uint64_t reusedImages{},changedImages{};
    // Resident and parked totals are current, the counters cover the interval.
    uint64_t composedBytes{},composedImages{},parkedBytes{},parkedImages{};
    uint64_t parks{},restores{},restoreNs{},longestRestoreNs{};
    uint64_t tiledImages{},tiledSaved{},tileMoves{},tileNs{};
    // Open decoders, their images and upload memory now. Pictures shown in
    // the interval, and those that found every image in use.
    uint64_t videos{},videoImages{},videoBytes{},videoStaging{},videoPictures{},videoLate{};
    double sampledGpuNs{};
    uint64_t warmImages{},warmWaitNs{},transparentClears{},localSingles{},localSingleBytes{},localCapacity{};
};
class Kernels {
    struct Impl;
    std::unique_ptr<Impl> context;
public:
    Kernels();
    ~Kernels();
    void start(VkDevice device,const VkPhysicalDeviceMemoryProperties &memory, const ComputeQueue &queue,
        PFN_vkGetDeviceProcAddr get, std::ostream &log,
        const std::filesystem::path &cacheRoot={},VkPipelineCache cache={});
    void stop();
    void reload();
    void prewarm(std::vector<std::filesystem::path> files,
                 const std::function<std::filesystem::path(uint64_t)> &imagePath={});
    void finish_prewarm();
    ComputeStats take_stats();
    // Render-thread counters since the last ten-second report.
    const ComputeStats *current_stats() const;
    void advance_images(uint64_t ms);
    void image_budget(uint64_t usage,uint64_t budget,uint64_t capacity);
    bool execute(const std::filesystem::path &file, Compute &cs);
    // A nonzero limit asks for a material copy without oversized DDS levels.
    std::shared_ptr<Texture> image(const View &source,u32 limit=0);
};
} // namespace ef
