#include "context.h"
#include "efmi/video_source.h"
#include <algorithm>
#include <ostream>

namespace ef {
namespace {
// The pictures of all videos on the card together.
constexpr uint64_t imageBudget=256ull<<20;
// One on screen, one on its way, and what recordings still sample.
constexpr size_t ringSize=4;
constexpr uint64_t watchedMs=250;     // since the last draw that showed it
constexpr uint64_t restMs=15'000;     // then the decoder goes
constexpr uint64_t forgetMs=180'000;  // and then the last picture

std::string name_of(const std::filesystem::path &path) {
    const auto name=path.filename().u8string();
    return {reinterpret_cast<const char *>(name.data()),name.size()};
}
}

Kernels::Impl::VideoMemory::~VideoMemory() {
    for (auto &s:slots) {
        if (s.buffer) owner.DestroyBuffer(owner.d,s.buffer,nullptr);
        if (s.memory) owner.FreeMemory(owner.d,s.memory,nullptr);
    }
}
// Called on the decoding thread, so that no frame waits for the pages.
std::span<unsigned char> Kernels::Impl::VideoMemory::reserve(size_t slot,size_t size) {
    auto &s=slots.at(slot);
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size=size;
    info.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    unsigned char *data{};
    // The reduction reads what the decoder wrote, hence cached memory.
    if (!owner.host_buffer(info,VK_MEMORY_PROPERTY_HOST_CACHED_BIT,s.buffer,s.memory,data)) return {};
    bytes.fetch_add(size,std::memory_order_relaxed);
    return {data,size};
}

// The picture to show now. It never waits: until the first one is there,
// and after a failure, the texture is black.
std::shared_ptr<Texture> Kernels::Impl::video_image(Data &data) {
    auto &list=videos.players;
    auto it=std::find_if(list.begin(),list.end(),[&](const auto &p) {return p->source.lock()==data.video;});
    if (it==list.end()) {
        it=list.insert(list.end(),std::make_unique<VideoPlayer>());
        (*it)->source=data.video;
    }
    auto &p=**it;
    p.usedMs=frameMs;
    data.dimensions();
    if (p.shown) return Texture::lease(p.shown);
    if (!black.data) {
        black.data=std::make_shared<Data>();
        black.data->image=black.data->opaqueBlank=true;
        black.data->width=black.data->height=1;
    }
    return ensure_image(black.data,false);
}

std::shared_ptr<Texture> Kernels::Impl::free_picture(VideoPlayer &p) {
    for (const auto &t:p.ring) if (t!=p.shown && !t->leased()) return t;
    if (p.ring.size()>=ringSize) return {};
    uint64_t used=0;
    for (const auto &other:videos.players) for (const auto &t:other->ring) used+=t->allocation;
    if (used+p.levels.bytes>imageBudget) {
        if (p.ring.size()<2) p.problem="no room left for videos";
        return {};
    }
    auto t=std::make_shared<Texture>();
    t->width=p.levels.levels[0].width;
    t->height=p.levels.levels[0].height;
    t->mips=p.levels.count;
    t->format=VK_FORMAT_B8G8R8A8_SRGB;
    if (!create_image(*t,false)) {
        p.problem="no memory for its images";
        return {};
    }
    // Recordings hold a lease, which tells when a picture can be replaced.
    t->composed=true;
    p.ring.push_back(t);
    return t;
}

bool Kernels::Impl::upload_pictures(std::vector<VideoUpload> &next) {
    auto &v=videos;
    if (!v.pool) {
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.queueFamilyIndex=family;
        if (CreateCommandPool(d,&ci,nullptr,&v.pool)!=VK_SUCCESS) {v.pool={};return false;}
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=v.pool;ai.commandBufferCount=1;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (AllocateCommandBuffers(d,&ai,&v.cmd)!=VK_SUCCESS) {v.cmd={};return false;}
        if (CreateFence(d,&fi,nullptr,&v.fence)!=VK_SUCCESS) {v.fence={};return false;}
    }
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (!v.cmd || !v.fence || ResetCommandPool(d,v.pool,0)!=VK_SUCCESS || BeginCommandBuffer(v.cmd,&info)!=VK_SUCCESS) return false;
    for (const auto &u:next) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.image=u.image->image;
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,u.image->mips,0,1};
        b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; // the old picture can go
        b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        CmdPipelineBarrier(v.cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
        std::array<VkBufferImageCopy,std::tuple_size_v<decltype(motion::PictureLevels::levels)>> copies{};
        for (u32 i=0;i<u.image->mips;++i) {
            const auto &level=u.player->levels.levels[i];
            copies[i].bufferOffset=level.offset;
            copies[i].imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0,1};
            copies[i].imageExtent={level.width,level.height,1};
        }
        CmdCopyBufferToImage(v.cmd,u.player->memory->slots[u.slot].buffer,u.image->image,b.newLayout,u.image->mips,copies.data());
        b.oldLayout=b.newLayout;
        b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
        b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT;
        CmdPipelineBarrier(v.cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&b);
    }
    if (EndCommandBuffer(v.cmd)!=VK_SUCCESS || ResetFences(d,1,&v.fence)!=VK_SUCCESS) return false;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount=1;submit.pCommandBuffers=&v.cmd;
    if (QueueSubmit(queue,1,&submit,v.fence)!=VK_SUCCESS) {lost=true;return false;}
    v.uploads=std::move(next);
    return true;
}

// Once per frame. A picture shows one or two frames after it is due, and no
// frame waits for the decoder or for the copy.
void Kernels::Impl::advance_videos() {
    auto &v=videos;
    std::erase_if(v.retired,[](const auto &p) {return p->video->ended();});
    if (v.players.empty() || lost) return;
    const auto now=Clock::now();
    const double step=v.last==Clock::time_point{}?0:std::min(std::chrono::duration<double>(now-v.last).count(),.25);
    v.last=now;
    if (!v.uploads.empty()) {
        const auto status=GetFenceStatus(d,v.fence);
        if (status==VK_SUCCESS) {
            for (auto &u:v.uploads) {
                u.player->shown=std::move(u.image);
                u.player->video->release(u.slot);
                ++stats.videoPictures;
            }
            v.uploads.clear();
        } else if (status!=VK_NOT_READY) {lost=true;return;}
    }
    const bool free=v.uploads.empty();
    std::vector<VideoUpload> next;
    std::erase_if(v.players,[&](auto &owner) {
        auto &p=*owner;
        const auto source=p.source.lock();
        const auto unused=frameMs>p.usedMs?frameMs-p.usedMs:0;
        const auto retire=[&] {
            auto rest=std::make_unique<VideoPlayer>();
            rest->memory=std::move(p.memory);
            rest->video=std::move(p.video);
            rest->video->finish();
            v.retired.push_back(std::move(rest));
        };
        if (!source) {
            if (!free) return false;
            if (p.video) retire();
            return true;
        }
        if (free && unused>restMs && p.video) {
            retire();
            std::erase_if(p.ring,[&](const auto &t) {return t!=p.shown;});
        }
        if (unused>forgetMs && !p.video) {
            p.ring.clear();
            p.shown.reset();
        }
        if (unused>watchedMs || p.failed) return false;
        if (!p.video) {
            p.memory=std::make_shared<VideoMemory>(*this);
            p.video=std::make_unique<motion::Video>(source->file,[memory=p.memory](size_t slot,size_t size) {
                return memory->reserve(slot,size);
            });
        }
        if (!source->time) source->clock+=step;
        p.video->want(source->time.value_or(source->clock),source->loop);
        const auto status=p.video->status();
        if (status.levels.count) {
            p.levels=status.levels;
            source->width=p.levels.levels[0].width;
            source->height=p.levels.levels[0].height;
            source->mips=p.levels.count;
        }
        if (!status.problem.empty()) p.problem=status.problem;
        if (free && p.problem.empty()) if (const auto picture=p.video->take()) {
            if (auto image=free_picture(p)) next.push_back({&p,picture->slot,std::move(image)});
            else {
                ++stats.videoLate;
                p.video->release(picture->slot);
            }
        }
        if (!p.problem.empty()) {
            p.failed=true;
            if (log) *log<<"Video left out: "<<name_of(source->file)<<": "<<p.problem<<'\n';
            retire();
        }
        return false;
    });
    if (!next.empty() && !upload_pictures(next))
        for (const auto &u:next) u.player->video->release(u.slot);
}

void Kernels::Impl::count_videos(ComputeStats &out) const {
    for (const auto &p:videos.players) {
        if (p->video) ++out.videos;
        for (const auto &t:p->ring) {
            ++out.videoImages;
            out.videoBytes+=t->allocation;
        }
        if (p->memory) out.videoStaging+=p->memory->bytes.load(std::memory_order_relaxed);
    }
}

void Kernels::Impl::stop_videos() {
    if (!videos.uploads.empty()) WaitForFences(d,1,&videos.fence,VK_TRUE,UINT64_MAX);
    videos.uploads.clear();
    // Joins the decoders before their memory goes.
    for (auto *list:{&videos.players,&videos.retired}) {
        for (auto &p:*list) p->video.reset();
        list->clear();
    }
    if (videos.fence) DestroyFence(d,videos.fence,nullptr);
    if (videos.pool) DestroyCommandPool(d,videos.pool,nullptr);
    videos={};
    black={};
}
} // namespace ef
