#include "images.h"
#include "efmi/formats.h"
#include <algorithm>
#include <bit>
#include <utility>

namespace ef {
// Integer texels are data for exact reads. A swizzle supplies the channels
// that a D3D format reads differently from its Vulkan storage.
struct PixelType {
    u32 dxgi;
    VkFormat format;
    enum Kind : uint8_t {Filtered,Uint,Sint} kind=Filtered;
    enum Swizzle : uint8_t {Same,AlphaOnly,Opaque} swizzle=Same;
};
static constexpr PixelType pixelTypes[]{
    {2,VK_FORMAT_R32G32B32A32_SFLOAT},{3,VK_FORMAT_R32G32B32A32_UINT,PixelType::Uint},
    {4,VK_FORMAT_R32G32B32A32_SINT,PixelType::Sint},
    {10,VK_FORMAT_R16G16B16A16_SFLOAT},{11,VK_FORMAT_R16G16B16A16_UNORM},
    {12,VK_FORMAT_R16G16B16A16_UINT,PixelType::Uint},{13,VK_FORMAT_R16G16B16A16_SNORM},
    {14,VK_FORMAT_R16G16B16A16_SINT,PixelType::Sint},
    {16,VK_FORMAT_R32G32_SFLOAT},{17,VK_FORMAT_R32G32_UINT,PixelType::Uint},{18,VK_FORMAT_R32G32_SINT,PixelType::Sint},
    {24,VK_FORMAT_A2B10G10R10_UNORM_PACK32},{25,VK_FORMAT_A2B10G10R10_UINT_PACK32,PixelType::Uint},
    {26,VK_FORMAT_B10G11R11_UFLOAT_PACK32},
    {28,VK_FORMAT_R8G8B8A8_UNORM},{29,VK_FORMAT_R8G8B8A8_SRGB},{30,VK_FORMAT_R8G8B8A8_UINT,PixelType::Uint},
    {31,VK_FORMAT_R8G8B8A8_SNORM},{32,VK_FORMAT_R8G8B8A8_SINT,PixelType::Sint},
    {34,VK_FORMAT_R16G16_SFLOAT},{35,VK_FORMAT_R16G16_UNORM},{36,VK_FORMAT_R16G16_UINT,PixelType::Uint},
    {37,VK_FORMAT_R16G16_SNORM},{38,VK_FORMAT_R16G16_SINT,PixelType::Sint},
    {41,VK_FORMAT_R32_SFLOAT},{42,VK_FORMAT_R32_UINT,PixelType::Uint},{43,VK_FORMAT_R32_SINT,PixelType::Sint},
    {49,VK_FORMAT_R8G8_UNORM},{50,VK_FORMAT_R8G8_UINT,PixelType::Uint},{51,VK_FORMAT_R8G8_SNORM},
    {52,VK_FORMAT_R8G8_SINT,PixelType::Sint},
    {54,VK_FORMAT_R16_SFLOAT},{56,VK_FORMAT_R16_UNORM},{57,VK_FORMAT_R16_UINT,PixelType::Uint},
    {58,VK_FORMAT_R16_SNORM},{59,VK_FORMAT_R16_SINT,PixelType::Sint},
    {61,VK_FORMAT_R8_UNORM},{62,VK_FORMAT_R8_UINT,PixelType::Uint},{63,VK_FORMAT_R8_SNORM},
    {64,VK_FORMAT_R8_SINT,PixelType::Sint},{65,VK_FORMAT_R8_UNORM,PixelType::Filtered,PixelType::AlphaOnly},
    {67,VK_FORMAT_E5B9G9R9_UFLOAT_PACK32},{85,VK_FORMAT_R5G6B5_UNORM_PACK16},{86,VK_FORMAT_A1R5G5B5_UNORM_PACK16},
    {87,VK_FORMAT_B8G8R8A8_UNORM},{91,VK_FORMAT_B8G8R8A8_SRGB},
    {88,VK_FORMAT_B8G8R8A8_UNORM,PixelType::Filtered,PixelType::Opaque},
    {93,VK_FORMAT_B8G8R8A8_SRGB,PixelType::Filtered,PixelType::Opaque},
    {71,VK_FORMAT_BC1_RGBA_UNORM_BLOCK},{72,VK_FORMAT_BC1_RGBA_SRGB_BLOCK},
    {74,VK_FORMAT_BC2_UNORM_BLOCK},{75,VK_FORMAT_BC2_SRGB_BLOCK},
    {77,VK_FORMAT_BC3_UNORM_BLOCK},{78,VK_FORMAT_BC3_SRGB_BLOCK},
    {80,VK_FORMAT_BC4_UNORM_BLOCK},{81,VK_FORMAT_BC4_SNORM_BLOCK},
    {83,VK_FORMAT_BC5_UNORM_BLOCK},{84,VK_FORMAT_BC5_SNORM_BLOCK},
    {95,VK_FORMAT_BC6H_UFLOAT_BLOCK},{96,VK_FORMAT_BC6H_SFLOAT_BLOCK},
    {98,VK_FORMAT_BC7_UNORM_BLOCK},{99,VK_FORMAT_BC7_SRGB_BLOCK}
};
static const PixelType *pixel_type(VkFormat format) {
    for (auto &t:pixelTypes) if (t.format==format) return &t;
    return nullptr;
}
static VkComponentMapping swizzle(u32 dxgi) {
    for (auto &t:pixelTypes) if (t.dxgi==dxgi) {
        if (t.swizzle==PixelType::AlphaOnly) return {VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_ZERO,
                                                     VK_COMPONENT_SWIZZLE_ZERO,VK_COMPONENT_SWIZZLE_R};
        if (t.swizzle==PixelType::Opaque) return {VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_IDENTITY,
                                                  VK_COMPONENT_SWIZZLE_IDENTITY,VK_COMPONENT_SWIZZLE_ONE};
    }
    return {};
}
VkFormat image_format(u32 dxgi) {
    for(auto &t:pixelTypes) if (t.dxgi==dxgi) return t.format;
    return VK_FORMAT_UNDEFINED;
}
u32 dxgi_format(VkFormat format) {
    if (format==VK_FORMAT_D32_SFLOAT) return 40;
    if (format==VK_FORMAT_D24_UNORM_S8_UINT) return 45;
    if (format==VK_FORMAT_D16_UNORM) return 55;
    if (format==VK_FORMAT_BC1_RGB_UNORM_BLOCK) return 71;
    if (format==VK_FORMAT_BC1_RGB_SRGB_BLOCK) return 72;
    const auto *type=pixel_type(format);
    return type?type->dxgi:0;
}
size_t image_bytes(VkFormat format,u32 w,u32 h) {
    const auto dxgi=dxgi_format(format);
    if (!image_format(dxgi)) return 0;
    const auto *info=dxgi_info(dxgi);
    return info->block?((size_t(w)+3)/4)*((size_t(h)+3)/4)*info->bytes:size_t(w)*h*info->bytes;
}
bool Texture::compatible(bool uintImage,bool sintImage) const {
    const auto *type=pixel_type(format);
    return uintImage==(type && type->kind==PixelType::Uint) && sintImage==(type && type->kind==PixelType::Sint);
}
Texture::~Texture() {
    release_image();
    release_parked();
}
void ImageStorage::destroy() {
    for (auto *item:{&base,&alternate,&view}) if (*item) destroyView(device,std::exchange(*item,{}),nullptr);
    for (auto view:shaped) destroyView(device,view,nullptr);
    shaped.clear();
    if (image) destroyImage(device,std::exchange(image,{}),nullptr);
    if (memory) freeMemory(device,std::exchange(memory,{}),nullptr);
}
ImageStorage Texture::storage_handles() const {
    ImageStorage result{device,image,view,alternate,base,memory,destroy,destroyView,freeMemory,tiled,{width,height}};
    for (const auto &item:shaped) result.shaped.push_back(item.view);
    return result;
}
void Texture::dispose(ImageStorage &&old) const {
    if (const auto worker=bin.lock()) worker->discard(std::move(old));
    else old.destroy();
}
void Texture::release_image() {
    auto old=storage_handles();
    image={};view={};alternate={};base={};memory={};
    shaped.clear();
    tiled=0;
    if (old.image || old.memory) dispose(std::move(old));
}
void Texture::adopt(ImageStorage &&next,uint64_t bytes) {
    if (const auto owner=leases.lock()) owner->retired.push_back(storage_handles());
    else dispose(storage_handles());
    leases.reset();
    image=next.image;view=next.view;alternate=next.alternate;base=next.base;memory=next.memory;
    shaped.clear();
    tiled=next.tiled;
    allocation=bytes;
    next={};
}
void Texture::release_parked() {
    if (parked.buffer) destroyBuffer(device,parked.buffer,nullptr);
    if (parked.memory) freeMemory(device,parked.memory,nullptr);
    parked={};
}
std::shared_ptr<Texture> Texture::lease(const std::shared_ptr<Texture> &t) {
    if (!t || !(t->composed || t->shareable)) return t;
    auto owner=t->leases.lock();
    if (!owner) {
        // The lease owns the texture too. A script can drop its data while
        // the commands that sample it are still running.
        owner=std::make_shared<Lease>(t);
        t->leases=owner;
    }
    return {std::move(owner),t.get()};
}

VkFormat paired_format(VkFormat format) {
    switch (dxgi_format(format)) {
    case 28:return image_format(29); case 29:return image_format(28);
    case 71:return image_format(72); case 72:return image_format(71);
    case 74:return image_format(75); case 75:return image_format(74);
    case 77:return image_format(78); case 78:return image_format(77);
    case 87:return image_format(91); case 91:return image_format(87);
    case 98:return image_format(99); case 99:return image_format(98);
    default:return VK_FORMAT_UNDEFINED;
    }
}
VkImageView Texture::sampled(uint16_t requested,VkImageViewType type) {
    auto other=requested && requested!=27 && requested!=dxgi_format(format)?paired_format(format):VK_FORMAT_UNDEFINED;
    if (other!=VK_FORMAT_UNDEFINED && dxgi_format(other)!=requested) other=VK_FORMAT_UNDEFINED;
    const bool plane=type==VK_IMAGE_VIEW_TYPE_2D;
    if (plane) {
        // The first layer of an array.
        if (other==VK_FORMAT_UNDEFINED) return view;
        if (alternate) return alternate;
    } else {
        if (type==VK_IMAGE_VIEW_TYPE_CUBE && !cube) return {};
        if (other==VK_FORMAT_UNDEFINED) other=format;
        for (const auto &item:shaped) if (item.type==type && item.format==other) return item.view;
    }
    // A storage image can be sampled through an sRGB view. Restrict the
    // alternate view to sampling because sRGB does not support UAV writes.
    VkImageViewUsageCreateInfo usage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    usage.usage=VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.pNext=&usage;
    info.image=image;info.viewType=type;info.format=other;info.components=components;
    info.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,mips,0,plane?1:type==VK_IMAGE_VIEW_TYPE_CUBE?6:layers};
    VkImageView result{};
    if (createView(device,&info,nullptr,&result)!=VK_SUCCESS) return {};
    if (plane) alternate=result;
    else shaped.push_back({type,other,result});
    return result;
}
VkImageView Texture::storage() {
    if (mips==1) return view;
    if (base) return base;
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image=image;info.viewType=VK_IMAGE_VIEW_TYPE_2D;info.format=format;
    info.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkImageView result{};
    if (createView(device,&info,nullptr,&result)!=VK_SUCCESS) return {};
    base=result;
    return result;
}

static size_t layout_bytes(ImagePixels &out,u32 count) {
    if (!count || count>u32(std::bit_width(std::max(out.width,out.height)))) return 0;
    size_t bytes=0;
    out.levels.resize(size_t(count)*out.layers);
    for (size_t k=0;k<out.levels.size();++k) {
        auto &level=out.levels[k];
        const auto i=u32(k%count);
        level.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,u32(k/count),1};
        level.imageExtent={std::max(1u,out.width>>i),std::max(1u,out.height>>i),1};
        auto n=image_bytes(out.format,level.imageExtent.width,level.imageExtent.height);
        if (!n) return 0;
        level.bufferOffset=(bytes+3)&~size_t(3);
        bytes=size_t(level.bufferOffset)+n;
    }
    return bytes>512ull*1024*1024?0:bytes;
}

bool plan_levels(ImagePixels &out,u32 count) {
    auto bytes=layout_bytes(out,count);
    if (!bytes) return false;
    out.bytes.resize(bytes);
    return true;
}

bool read_pixels(const std::filesystem::path &file,ImagePixels &out) {
    return read_pixels(file,out,[&](size_t size) {
        out.bytes.resize(size);
        return std::span(out.bytes);
    });
}

u32 skipped_levels(VkFormat format,u32 width,u32 height,u32 mips,u32 limit) {
    const auto dxgi=dxgi_format(format);
    const auto *type=pixel_type(format);
    if (!limit || !dxgi || !type) return 0;
    // Integer images are data, read by texel position rather than filtered.
    if (type->kind!=PixelType::Filtered) return 0;
    const u32 least=dxgi_info(dxgi)->block?4:1;
    for (u32 skip=0;skip<mips;++skip) {
        const u32 w=width>>skip,h=height>>skip;
        if (w<least || h<least) return 0;
        if (std::max(w,h)<=limit) return skip;
    }
    return 0;
}

u32 skipped_levels(const std::filesystem::path &file,u32 limit) {
    ImageFile source;
    if (!limit || !open_image(file,source) || !source.dds || source.layers>1) return 0;
    return skipped_levels(image_format(source.dxgi),source.width,source.height,source.mips,limit);
}

bool read_pixels(const std::filesystem::path &file,ImagePixels &out,const PixelDestination &destination,u32 limit) {
    ImageFile source;
    if (!destination || !open_image(file,source,destination)) return false;
    out.width=source.width;out.height=source.height;
    out.format=image_format(source.dxgi);
    out.components=swizzle(source.dxgi);
    out.layers=source.layers;out.cube=source.cube;
    // Start at a smaller stored level. No texel is decoded or resampled.
    const auto skip=source.dds && source.layers==1?skipped_levels(out.format,out.width,out.height,source.mips,limit):0;
    size_t skipped=0;
    for (u32 i=0;i<skip;++i) skipped+=image_bytes(out.format,out.width>>i,out.height>>i);
    out.width>>=skip;out.height>>=skip;
    const auto bytes=layout_bytes(out,source.mips-skip);
    if (!bytes) return false;
    if (!source.dds) return true;
    auto *f=source.dds.get();
    if (skipped && _fseeki64(f,skipped,SEEK_CUR)) return false;
    auto dst=destination(bytes);
    if (dst.size()<bytes) return false;
    for (const auto &level:out.levels) {
        const auto size=image_bytes(out.format,level.imageExtent.width,level.imageExtent.height);
        if (std::fread(dst.data()+level.bufferOffset,1,size,f)!=size) return false;
    }
    return true;
}
}
