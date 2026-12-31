#pragma once
#include "vulkan/resources/images.h"
#include <condition_variable>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace ef {
struct ComputeQueue;

// How the 64 KiB blocks of one image map to memory. Equal blocks share one
// allocation and blocks of zeros stay unbound, which the device reads as zero.
struct BlockPlan {
    static constexpr VkDeviceSize block=64u<<10;
    // Memory offsets are relative to the image's own allocation.
    std::vector<VkSparseImageMemoryBind> binds;
    // One stored copy of each distinct block, from tightly described levels.
    std::vector<VkBufferImageCopy> copies;
    u32 blocks{},stored{};
    VkDeviceSize bytes() const {return stored*block;}
};
// Levels must start at the offsets given and cover whole blocks. Returns
// nothing when the block shape does not divide a level evenly.
std::optional<BlockPlan> plan_blocks(VkFormat format,VkExtent3D shape,std::span<const VkBufferImageCopy> levels,
                                     std::span<const unsigned char> pixels);

// Mod layers and outfit sheets are large, and much of their area repeats.
// A worker moves such images to sparse storage after their upload. Extent,
// format, levels and every texel stay the same. Only the render thread
// changes a texture, and commands in flight keep the storage they recorded.
class TiledImages : public ImageBin, public std::enable_shared_from_this<TiledImages> {
public:
    static constexpr VkDeviceSize minimum=8u<<20;
    // Wardrobe scripts repaint an image over several frames.
    static constexpr uint64_t settleMs=2000,quietMs=1000,patienceMs=30'000;
    struct Totals {uint64_t saved{};u32 images{};};
    uint64_t moved{},workerNs{};

    static std::shared_ptr<TiledImages> start(VkDevice device,const VkPhysicalDeviceMemoryProperties &memory,
        const ComputeQueue &queue,PFN_vkGetDeviceProcAddr get);
    ~TiledImages();
    // Join the worker and release everything it holds. Later images are
    // destroyed where they are released.
    void stop();
    void add(const std::shared_ptr<Texture> &t);
    // Uploads and wardrobe passes come in bursts and wait for the same card.
    // Leave it to them until they stop for a moment.
    void postpone(uint64_t now) {active=now;}
    // Adopt a finished image and pick the next one. Returns the bytes that
    // left the file cache with it.
    uint64_t advance(uint64_t now);
    void discard(ImageStorage &&storage) override;
    Totals totals() const;
private:
#define EF_TILED_API(X) X(GetDeviceQueue) X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) \
    X(ResetCommandPool) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(ResetFences) \
    X(WaitForFences) X(QueueSubmit) X(QueueBindSparse) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) \
    X(BindBufferMemory) X(MapMemory) X(AllocateMemory) X(FreeMemory) X(CreateImage) X(DestroyImage) \
    X(GetImageMemoryRequirements) X(GetImageSparseMemoryRequirements) X(CreateImageView) X(DestroyImageView) \
    X(CmdPipelineBarrier) X(CmdCopyImageToBuffer) X(CmdCopyBufferToImage)
#define FIELD(fn) PFN_vk##fn fn{};
    EF_TILED_API(FIELD)
#undef FIELD
    VkDevice d{};
    VkPhysicalDeviceMemoryProperties properties{};
    std::vector<u32> families;
    VkQueue queue{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkBuffer staging{};
    VkDeviceMemory stagingMemory{};
    unsigned char *mapped{};
    VkDeviceSize capacity{};

    std::vector<std::weak_ptr<Texture>> images;
    uint64_t next{},active{};
    // The worker reads the source through a lease, so neither eviction, a
    // script write nor a move to system memory can touch it meanwhile.
    struct Job {
        std::shared_ptr<Texture> lease;
        ImageStorage source;
        VkFormat format{};
        VkComponentMapping components{};
        u32 width{},height{},mips{};
        VkDeviceSize allocation{};
        // Filled in by the worker. Empty when the move gains too little.
        ImageStorage result;
        VkDeviceSize bytes{};
        uint64_t ns{};
    };
    std::optional<Job> job;
    enum class State {Idle,Queued,Running,Done} state=State::Idle;
    std::vector<ImageStorage> bin;
    bool stopping{},lost{};
    std::mutex guard;
    std::condition_variable wake;
    std::thread worker;

    void loop();
    void convert(Job &job);
    bool build(Job &job,std::span<const VkBufferImageCopy> levels,VkDeviceSize bytes);
    bool reserve(VkDeviceSize bytes);
    void release_staging();
    bool begin();
    bool finish();
    bool wait(VkResult submitted);
    void transition(VkImage image,u32 mips,VkImageLayout from,VkImageLayout to,VkAccessFlags before,VkAccessFlags after);
    void destroy(ImageStorage &storage);
};
} // namespace ef
