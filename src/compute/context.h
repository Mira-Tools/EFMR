#pragma once
#include "kernels.h"
#include "composed_images.h"
#include "dispatch_cache.h"
#include "motion/video.h"
#include "image_prewarm.h"
#include "module_cache.h"
#include "tiled_images.h"
#include "efmi/small_kernels.h"
#include "shader/shader.h"
#include "vulkan/resources/images.h"
#include "vulkan/resources/upload_ranges.h"
#include <atomic>
#include <chrono>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace ef {
#define EF_COMPUTE_API(X) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
    X(ResetCommandPool) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreateDescriptorPool) X(DestroyDescriptorPool) X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateComputePipelines) X(DestroyPipeline) \
    X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateBuffer) X(GetBufferMemoryRequirements) \
    X(AllocateMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory) X(FreeMemory) X(DestroyBuffer) \
    X(CreateBufferView) X(DestroyBufferView) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdDispatch) \
    X(CmdPipelineBarrier) X(QueueSubmit) X(CreateFence) X(WaitForFences) X(GetFenceStatus) X(ResetFences) X(DestroyFence) \
    X(CreateImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImage) \
    X(DestroyImageView) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdClearColorImage) X(CmdCopyImage) X(CmdCopyBuffer) X(CreateSampler) X(DestroySampler)

struct Kernels::Impl {
#define FIELD(fn) PFN_vk##fn fn{};
    EF_COMPUTE_API(FIELD)
#undef FIELD
    struct Kernel {
        std::once_flag initialize;
        std::string error;
        SmallKernel small=SmallKernel::None;
        VkPipeline pipeline{};
        VkPipelineLayout layout{};
        VkDescriptorSetLayout descriptors{};
        VkDescriptorPool pool{};
        VkDescriptorSet set{};
        VkDescriptorPool reversePool{};
        VkDescriptorSet reverse{};
        Interface slots;
        ParameterReads parameters;
        u32 dispatches{};
        bool current=true;
    };
    VkDevice d{};
    VkPhysicalDeviceMemoryProperties properties{};
    VkQueue queue{};
    u32 family{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkQueryPool timestamps{};
    PFN_vkDestroyQueryPool destroyQueries{};
    PFN_vkCmdResetQueryPool resetQueries{};
    PFN_vkCmdWriteTimestamp stamp{};
    PFN_vkGetQueryPoolResults queryResults{};
    uint64_t timestampMask{};
    double nsPerTick{};
    VkBuffer scratch{};
    VkDeviceMemory memory{};
    unsigned char *mapped{};
    size_t capacity{};
    struct IterationStorage {
        VkBuffer buffer{};
        VkDeviceMemory memory{};
        VkDeviceSize capacity{},bytes{};
        VkBufferCopy outputs[2]{};
        uint64_t usedMs{};
    } local;
    uint64_t frameMs{};
    bool allowLocal=true;
    // One composed image on its way to system memory: first the worker
    // allocates the storage, then the private queue copies the pixels.
    struct Parking {
        std::weak_ptr<Texture> image;
        std::shared_ptr<Texture> lease;
        std::future<Texture::Parked> storage;
        Texture::Parked target;
        uint64_t sampledMs{};
        VkCommandPool pool{};
        VkCommandBuffer cmd{};
        VkFence fence{};
    } parking;
    ComposedImages composed;
    std::shared_ptr<TiledImages> tiles;
    // Videos that textures show, see video_images.cpp.
    struct VideoMemory {
        Impl &owner;
        struct Slot {VkBuffer buffer{};VkDeviceMemory memory{};};
        std::array<Slot,motion::Video::slots> slots{};
        std::atomic<uint64_t> bytes{};
        explicit VideoMemory(Impl &impl):owner(impl) {}
        ~VideoMemory();
        std::span<unsigned char> reserve(size_t slot,size_t size);
    };
    struct VideoPlayer {
        std::weak_ptr<VideoSource> source;
        std::shared_ptr<VideoMemory> memory; // outlives the decoder below
        std::unique_ptr<motion::Video> video;
        motion::PictureLevels levels;
        std::vector<std::shared_ptr<Texture>> ring;
        std::shared_ptr<Texture> shown;
        std::string problem;
        uint64_t usedMs{};
        bool failed{};
    };
    struct VideoUpload {VideoPlayer *player{};size_t slot{};std::shared_ptr<Texture> image;};
    struct {
        std::vector<std::unique_ptr<VideoPlayer>> players,retired;
        std::vector<VideoUpload> uploads; // on the private queue
        VkCommandPool pool{};
        VkCommandBuffer cmd{};
        VkFence fence{};
        std::chrono::steady_clock::time_point last{};
    } videos;
    View black;
    std::shared_ptr<Texture> video_image(Data &data);
    std::shared_ptr<Texture> free_picture(VideoPlayer &player);
    bool upload_pictures(std::vector<VideoUpload> &next);
    void advance_videos();
    void count_videos(ComputeStats &out) const;
    void stop_videos();
    struct StaticInput {
        VkBuffer buffer{};
        VkDeviceMemory memory{};
        size_t bytes{};
        uint64_t lastUse{};
    };
    std::map<std::filesystem::path,StaticInput> staticInputs;
    struct SparseInput {
        VkBuffer buffer{};
        VkDeviceMemory memory{};
        unsigned char *mapped{};
        size_t capacity{},offset{},length{};
        UploadRanges ranges;
        std::weak_ptr<Data> source;
        uint64_t revision{},lastUse{};
    };
    std::vector<SparseInput> sparseInputs;
    size_t staticBytes{};
    uint64_t serial{};
    std::vector<VkBufferView> views;
    // A path resolves once per reload. Identical expanded source across
    // different Mods can share one compiled kernel on this device.
    std::map<std::filesystem::path,Kernel *> paths;
    std::unordered_map<std::string,Kernel> programs;
    ShaderModules modules;
    VkPipelineCache pipelineCache{};
    std::mutex programMutex;
    std::jthread worker;
    std::atomic_uint64_t precompiled{},backgroundNs{},reloadHits{};
    std::ostream *log{};
    std::vector<u32> families;
    View blank,blankUint,blankSint,discard;
    std::set<std::pair<std::filesystem::path,u32>> reported;
    VkSampler sampler{};
    bool lost{};
    ComputeStats stats;
    DispatchCache recent;
    FileTextures files;
    ImagePrewarm imageHints;
    using Clock=std::chrono::steady_clock;
    static uint64_t elapsed(Clock::time_point start) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
    }

    void clear_cache(bool reloading=false);
    ~Impl();
    void setup_timestamps(PFN_vkGetDeviceProcAddr get,const ComputeQueue &info);
    void clear_views();
    void clear_buffer();
    void release_sparse(SparseInput &input);
    bool host_buffer(const VkBufferCreateInfo &bi,VkMemoryPropertyFlags preferred,
                     VkBuffer &buffer,VkDeviceMemory &allocation,unsigned char *&ptr);
    bool allocate(size_t size);
    void release_input(StaticInput &input);
    VkBuffer sparse_input(const View &v,std::span<const unsigned char> bytes);
    VkBuffer resident(const View &v,std::span<const unsigned char> bytes);
    bool create(Kernel &k,const std::string &source,bool background);
    Kernel &program(std::string source,bool background);
    void cancel_prewarm();
    void warm(std::vector<std::filesystem::path> files);
    std::shared_ptr<Texture> ensure_image(std::shared_ptr<Data> data,bool write,u32 limit=0,DecodedImage *decoded=nullptr);
    bool create_image(Texture &t,bool writable);
    Texture::Parked park_storage(VkDeviceSize bytes) const;
    void drop(Texture::Parked &storage);
    bool copy_out(const Texture &t,VkBuffer target);
    void advance_parking();
    void stop_parking();
    bool restore(Texture &t);
    bool image_binding(const Register &r,Compute &cs,VkDescriptorImageInfo &image,DecodedImage *decoded);
    bool dispatch(const std::filesystem::path &path,Compute &cs);
    bool begin();
    bool finish(uint64_t &waitNs);
    bool reserve_iterations(VkDeviceSize bytes);
    void release_iterations();
    void stage_large_output(const Kernel &k,const Compute &cs,std::span<VkDescriptorBufferInfo> infos,
                            VkDeviceSize bytes);
    void transfer_local(bool upload,u32 outputs=0);
    std::optional<size_t> reverse_bindings(Kernel &k,const Compute &cs,std::vector<VkWriteDescriptorSet> writes,
                                           std::span<VkDescriptorBufferInfo> infos,VkDeviceSize bytes);
    void record_iterations(const Kernel &k,const Compute &cs,u32 count);
    bool submit(Kernel &k,const Compute &cs,const std::vector<VkWriteDescriptorSet> &writes,u32 steps);
};
} // namespace ef
