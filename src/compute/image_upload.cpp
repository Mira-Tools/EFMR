#include "context.h"
#include <algorithm>
#include <cstring>
#include <ostream>

namespace ef {
// Create the image, its memory and its default view from the description
// already in the texture. A failure leaves cleanup to the texture.
bool Kernels::Impl::create_image(Texture &t,bool writable) {
    t.device=d;t.createView=CreateImageView;
    t.destroy=DestroyImage;t.destroyView=DestroyImageView;t.freeMemory=FreeMemory;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    if (paired_format(t.format)!=VK_FORMAT_UNDEFINED) ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
    if (t.cube) ci.flags|=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    ci.imageType=VK_IMAGE_TYPE_2D;ci.extent={t.width,t.height,1};
    ci.format=t.format;ci.arrayLayers=t.layers;ci.mipLevels=t.mips;ci.samples=VK_SAMPLE_COUNT_1_BIT;
    ci.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (writable) ci.usage|=VK_IMAGE_USAGE_STORAGE_BIT;
    if (families.size()>1) {
        ci.sharingMode=VK_SHARING_MODE_CONCURRENT;
        ci.queueFamilyIndexCount=u32(families.size());
        ci.pQueueFamilyIndices=families.data();
    }
    if (CreateImage(d,&ci,nullptr,&t.image)!=VK_SUCCESS) {t.image={};return false;}
    VkMemoryRequirements requirements{};
    GetImageMemoryRequirements(d,t.image,&requirements);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize=requirements.size;
    for (u32 i=0;i<properties.memoryTypeCount;++i) if ((requirements.memoryTypeBits&(1u<<i)) &&
        (properties.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
        ai.memoryTypeIndex=i;
        if (AllocateMemory(d,&ai,nullptr,&t.memory)==VK_SUCCESS) break;
        t.memory={};
    }
    if (!t.memory || BindImageMemory(d,t.image,t.memory,0)!=VK_SUCCESS) return false;
    t.allocation=t.full=requirements.size;
    t.settled=false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image=t.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=t.format;vi.components=t.components;
    vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,t.mips,0,1};
    if (CreateImageView(d,&vi,nullptr,&t.view)!=VK_SUCCESS) {t.view={};return false;}
    return true;
}
std::shared_ptr<Texture> Kernels::Impl::ensure_image(std::shared_ptr<Data> data,bool write,u32 limit,DecodedImage *decoded) {
    if (!data || (!data->image && data->file.empty()) || !queue || lost) return {};
    if (data->video) return write?nullptr:video_image(*data);
    // Never substitute a cleared Mod texture for a bound game image.
    // Compute queues may not own the original image or its layout.
    if (data->gamePixels && (write || !data->gamePixels(nullptr))) return {};
    if (write) data->before_write();
    if (data->texture && data->texture->composed) {
        auto &t=*data->texture;
        if (!t.resident() && !restore(t)) return {};
        t.lastSampleMs=frameMs;
    }
    if (data->texture && !write) return Texture::lease(data->texture);
    if (data->texture && data->texture.use_count()==1 && !data->texture->tiled &&
        data->texture->format==VK_FORMAT_R8G8B8A8_UNORM) {
        data->texture->changedMs=frameMs;
        data->texture->settled=false;
        return Texture::lease(data->texture);
    }
    // Only an unmodified file can have a reduced copy. A file without
    // enough of its own levels shares the full-size upload instead.
    if (write || data->file.empty() || data->gamePixels) limit=0;
    if (limit) limit=files.material_limit(*data,limit);
    auto old=data->texture;
    // A write gets a private copy even when it starts from a cached
    // file. Other views can continue sampling the unmodified source.
    if (!old && !data->file.empty() && !data->gamePixels) {
        old=files.get(*data,limit);
        if (old && !write) return Texture::lease(old);
    }
    ImagePixels pixels;
    const bool fromFile=!old && !data->file.empty();
    const bool fromGame=!old && bool(data->gamePixels);
    // Capture before reading. An edit during decoding must invalidate
    // the upload on the next reload even if the file length is unchanged.
    FileTextures::Probe probe;
    const auto started=Clock::now();
    if (fromFile && !fromGame) imageHints.visit(data->file);
    if (fromFile && !fromGame && !write) {
        if (decoded) probe=std::move(decoded->probe);
        else probe.open(data->file);
        if (auto resident=files.alias(*data,probe,limit)) return Texture::lease(resident);
    }
    if (fromGame && !data->gamePixels(&pixels)) return {};
    bool transparent=false;
    uint64_t decodeNs{},warmWait{};
    if (fromFile) {
        const auto decoding=Clock::now();
        Bytes encoded;
        std::unique_ptr<DecodedImage> warm;
        if (write && !fromGame && data->file.extension()==L".png") {
            probe.open(data->file);
            transparent=files.transparent_source(probe,encoded,pixels);
        } else if (!decoded && !limit && probe.stream && probe.version && imageHints.pending(data->file)) {
            warm=imageHints.take(data->file,probe.version);
            if (warm) {
                ++stats.warmImages;
                warmWait=elapsed(decoding);
                stats.warmWaitNs+=warmWait;
                probe.workerNs=warm->probe.workerNs;
                decoded=warm.get();
            }
        }
        // The private queue has completed its previous submission. Decode
        // directly into its coherent upload buffer, including each DDS mip.
        if (!transparent) {
            if (decoded) {
                if (!allocate(decoded->bytes)) return {};
                std::memcpy(mapped,decoded->storage.get(),decoded->bytes);
                pixels=std::move(decoded->pixels);
            } else if (!read_pixels(data->file,pixels,[this](size_t size) {
                return allocate(size)?std::span(mapped,size):std::span<unsigned char>{};
            },limit)) return {};
            if (!encoded.empty()) transparent=files.remember_transparent(std::move(encoded),pixels,mapped);
            ++stats.decoded;
        }
        probe.stream.reset();
        decodeNs=elapsed(decoding);
        stats.decodeNs+=decodeNs;
        if (limit) ++stats.reducedImages;
        data->image=true;
        // Scripts keep the file's own extent. Only the reduced copy differs.
        if (!limit) {
            data->width=pixels.width;data->height=pixels.height;
            data->mips=u32(pixels.levels.size()/pixels.layers);
            if (!data->layers) data->layers=pixels.layers;
            data->fileInspected=true;
        }
        if (data->format.empty()) data->format="dxgi"+std::to_string(dxgi_format(pixels.format));
        if (pixels.format==VK_FORMAT_R8G8B8A8_UNORM || pixels.format==VK_FORMAT_R8G8B8A8_SRGB) {
            if (data->format=="r8g8b8a8_unorm_srgb") pixels.format=VK_FORMAT_R8G8B8A8_SRGB;
            if (data->format=="r8g8b8a8_unorm") pixels.format=VK_FORMAT_R8G8B8A8_UNORM;
        }
    }
    const u32 width=limit?pixels.width:data->width,height=limit?pixels.height:data->height;
    if (!width || !height || width>16384 || height>16384) return {};
    auto t=std::make_shared<Texture>();
    t->width=width;t->height=height;
    const auto maxLevels=u32(std::bit_width(std::max(t->width,t->height)));
    t->mips=limit?u32(pixels.levels.size()):old?old->mips:data->mips?std::min(data->mips,maxLevels):maxLevels;
    t->format=old?old->format:(fromFile || fromGame)?pixels.format:
        data->format=="r32_uint"?VK_FORMAT_R32_UINT:data->format=="r32_sint"?VK_FORMAT_R32_SINT:VK_FORMAT_R8G8B8A8_UNORM;
    t->components=old?old->components:pixels.components;
    // Scripts write to single images only.
    if (fromFile) {t->layers=pixels.layers;t->cube=pixels.cube;}
    if (write && t->layers>1) return {};
    if (write && t->format==VK_FORMAT_R8G8B8A8_SRGB) t->format=VK_FORMAT_R8G8B8A8_UNORM;
    const bool writable=!fromGame && t->format==VK_FORMAT_R8G8B8A8_UNORM;
    if (write && !writable) return {};
    if (!create_image(*t,writable)) return {};
    if (fromGame) {
        if (!allocate(pixels.bytes.size())) return {};
        memcpy(mapped,pixels.bytes.data(),pixels.bytes.size());
    }
    if (!begin()) return {};
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image=t->image;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,t->mips,0,t->layers};
    barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    if ((fromFile || fromGame) && !transparent) {
        // Keep only the advance table from the exact file generation
        // uploaded here. Writes and game images never inherit this table.
        if (fromFile && !write && t->width==256 && t->height==96 &&
            (t->format==VK_FORMAT_B8G8R8A8_UNORM || t->format==VK_FORMAT_R8G8B8A8_UNORM) &&
            t->components.r==VK_COMPONENT_SWIZZLE_IDENTITY) {
            const auto red=t->format==VK_FORMAT_B8G8R8A8_UNORM?2u:0u;
            t->glyphs=std::make_shared<GlyphWidths>(glyph_widths(mapped+pixels.levels[0].bufferOffset,red));
        }
        CmdCopyBufferToImage(cmd,scratch,t->image,barrier.newLayout,u32(pixels.levels.size()),pixels.levels.data());
    } else if (old) {
        std::vector<VkImageCopy> copies(t->mips);
        for (u32 i=0;i<t->mips;++i) {
            auto &copy=copies[i];
            copy.srcSubresource=copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0,1};
            copy.extent={std::max(1u,t->width>>i),std::max(1u,t->height>>i),1};
        }
        CmdCopyImage(cmd,old->image,VK_IMAGE_LAYOUT_GENERAL,t->image,barrier.newLayout,t->mips,copies.data());
    } else {
        VkClearColorValue zero{};
        if (!transparent && data->opaqueBlank) zero.float32[3]=1;
        CmdClearColorImage(cmd,t->image,barrier.newLayout,&zero,1,&barrier.subresourceRange);
    }
    barrier.oldLayout=barrier.newLayout;
    barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    if (!finish(stats.imageWaitNs)) return {};
    ++stats.images;
    if (transparent) ++stats.transparentClears;
    if (tiles && t->allocation>=ComposedImages::minimum) {
        tiles->postpone(frameMs);
        t->changedMs=frameMs;
        if (t->allocation>=TiledImages::minimum && t->layers==1 && !t->cube) tiles->add(t);
    }
    if (fromFile && !write && !fromGame) {
        files.add(*data,t,probe.version,limit,probe.stamp,probe.workerNs+elapsed(started)-warmWait);
        if (!limit && probe.version && std::max(decodeNs,probe.workerNs)>=10'000'000 &&
            t->mips==1 && size_t(t->width)*t->height<=4096ull*4096 && data->file.extension()==L".png")
            imageHints.remember(data->file,std::max(decodeNs,probe.workerNs));
    } else {
        data->fileTexture.reset();
        data->texture=t;
        if (writable && t->allocation>=ComposedImages::minimum) {
            t->composed=true;
            t->lastSampleMs=frameMs;
            composed.add(t);
        }
    }
    return Texture::lease(t);
}
bool Kernels::Impl::image_binding(const Register &r,Compute &cs,VkDescriptorImageInfo &image,DecodedImage *decoded) {
    if (r.type==VK_DESCRIPTOR_TYPE_SAMPLER) {
        if (!sampler) {
            VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            si.magFilter=si.minFilter=VK_FILTER_LINEAR;
            si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR;si.maxLod=VK_LOD_CLAMP_NONE;
            si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            if (CreateSampler(d,&si,nullptr,&sampler)!=VK_SUCCESS) return false;
        }
        image.sampler=sampler;
        return true;
    }
    bool write=r.type==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    const auto type=write?VK_IMAGE_VIEW_TYPE_2D:r.view_type();
    if (write?(r.sintImage || r.uintImage):type==VK_IMAGE_VIEW_TYPE_MAX_ENUM) return false;
    if (write?(r.binding<192 || r.binding>=208):(r.binding<32 || r.binding>=160)) return false;
    auto &v=write?cs.uav[r.binding-192]:cs.inputs[r.binding-32];
    auto &dummy=write?discard:r.uintImage?blankUint:r.sintImage?blankSint:blank;
    if (!v.data && !dummy.data) {
        dummy.data=std::make_shared<Data>();dummy.data->image=true;
        if (r.uintImage) dummy.data->format="r32_uint";
        if (r.sintImage) dummy.data->format="r32_sint";
        dummy.data->width=dummy.data->height=1;
    }
    auto t=ensure_image(v.data?v.data:dummy.data,write,0,decoded);
    if (!t || !t->compatible(r.uintImage,r.sintImage)) return false;
    image.imageView=write?t->storage():t->sampled(v.viewFormat,type);
    image.imageLayout=VK_IMAGE_LAYOUT_GENERAL;
    return image.imageView!=VK_NULL_HANDLE;
}
} // namespace ef
