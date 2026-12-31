#pragma once
#include "efmi/image_file.h"
#include "efmi/text_layout.h"
#include <vulkan/vulkan.h>
#include <memory>

namespace ef {
struct ImagePixels {
    VkFormat format{};
    VkComponentMapping components{};
    u32 width{}, height{}, layers=1;
    bool cube{};
    Bytes bytes;
    std::vector<VkBufferImageCopy> levels;
};
// Everything that has to be released with one allocation of an image.
struct ImageStorage {
    VkDevice device{};
    VkImage image{};
    VkImageView view{},alternate{},base{};
    VkDeviceMemory memory{};
    PFN_vkDestroyImage destroyImage{};
    PFN_vkDestroyImageView destroyView{};
    PFN_vkFreeMemory freeMemory{};
    // Leading levels with their blocks bound one by one (tiled_images.h).
    u32 tiled{};
    VkExtent2D extent{};
    std::vector<VkImageView> shaped{};
    void destroy();
};
// Takes storage that no command uses any more, from any thread.
struct ImageBin {
    virtual ~ImageBin()=default;
    virtual void discard(ImageStorage &&storage)=0;
};
struct Texture {
    VkDevice device{};
    VkImage image{};
    VkImageView view{};
    VkImageView alternate{};
    VkImageView base{};
    VkDeviceMemory memory{};
    uint64_t allocation{},lastSampleMs{};
    // Bytes of an ordinary allocation, also while the blocks are shared.
    uint64_t full{},changedMs{};
    u32 tiled{};
    bool shareable{},settled{},cached{};
    std::weak_ptr<ImageBin> bin;
    std::shared_ptr<const GlyphWidths> glyphs;
    VkFormat format{};
    VkComponentMapping components{};
    u32 width{},height{},mips=1,layers=1;
    bool cube{};
    // Array and cube views, made on first use.
    struct Shaped {VkImageViewType type{};VkFormat format{};VkImageView view{};};
    std::vector<Shaped> shaped;
    PFN_vkDestroyImage destroy{};
    PFN_vkCreateImageView createView{};
    PFN_vkDestroyImageView destroyView{};
    PFN_vkFreeMemory freeMemory{};
    // A composed image can leave the graphics card while nothing draws it.
    // Script data and its snapshots share this object, so its pixels move
    // without touching any of them. Recorded commands hold a lease instead,
    // which tells their use of the image apart from script ownership.
    struct Parked {VkBuffer buffer{};VkDeviceMemory memory{};uint64_t bytes{};} parked;
    PFN_vkDestroyBuffer destroyBuffer{};
    bool composed{};
    struct Lease {
        std::shared_ptr<Texture> texture;
        // Storage that this lease recorded and the texture has since replaced.
        std::vector<ImageStorage> retired;
        explicit Lease(std::shared_ptr<Texture> t):texture(std::move(t)) {}
        ~Lease() {for (auto &old:retired) texture->dispose(std::move(old));}
    };
    std::weak_ptr<Lease> leases;
    static std::shared_ptr<Texture> lease(const std::shared_ptr<Texture> &t);
    bool leased() const {return !leases.expired();}
    bool resident() const {return image!=VK_NULL_HANDLE;}
    ImageStorage storage_handles() const;
    // Continue with the same pixels in other storage. A running command
    // keeps the previous storage through its lease.
    void adopt(ImageStorage &&next,uint64_t bytes);
    void dispose(ImageStorage &&old) const;
    void release_image();
    void release_parked();
    ~Texture();
    bool compatible(bool uintImage=false,bool sintImage=false) const;
    VkImageView sampled(uint16_t requested,VkImageViewType type=VK_IMAGE_VIEW_TYPE_2D);
    VkImageView storage();
};
VkFormat paired_format(VkFormat format);
bool plan_levels(ImagePixels &out,u32 count);
bool read_pixels(const std::filesystem::path &file,ImagePixels &out);
// A nonzero limit leaves out the leading DDS levels that exceed it (see
// skipped_levels). Other files and levels are read unchanged.
bool read_pixels(const std::filesystem::path &file,ImagePixels &out,const PixelDestination &destination,u32 limit=0);
// Leading stored levels to leave out so the long edge fits within limit.
// Block formats keep a whole 4x4 block in both dimensions. Zero when the
// file's own levels cannot reach the limit, or for integer formats.
u32 skipped_levels(VkFormat format,u32 width,u32 height,u32 mips,u32 limit);
// The same decision from a file header alone. Zero for non-DDS files.
u32 skipped_levels(const std::filesystem::path &file,u32 limit);
VkFormat image_format(u32 dxgi);
u32 dxgi_format(VkFormat format);
size_t image_bytes(VkFormat format,u32 width,u32 height);
}
