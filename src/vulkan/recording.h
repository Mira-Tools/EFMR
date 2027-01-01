#pragma once
#include "resources/buffers.h"
#include "resources/upload_ranges.h"

namespace ef {struct DrawEdits;}
namespace ef::ttl {struct ReplayResources;struct Pending;}
namespace ef::vk {
struct ArgumentCapture;
struct LuminanceCapture;
struct SceneDraw;
// Owned by a command buffer until its next successful begin, or until its
// pool is reset or destroyed. Queue presentation does not imply completion.
struct Page {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    unsigned char *ptr{};
    size_t capacity{}, used{};
    size_t slot{}; // size of every allocation in a window page
    ef::UploadRanges ranges;
};
struct Recording {
    // Optional, enabled only by an eligible replay recording. No other
    // command buffer can borrow these private descriptor or upload pages.
    std::shared_ptr<ttl::ReplayResources> replay;
    std::shared_ptr<ttl::Pending> pending;
    std::shared_ptr<ArgumentCapture> arguments;
    std::shared_ptr<LuminanceCapture> luminance;
    std::shared_ptr<SceneDraw> scene; // HDR: the final pass waiting for its pass to end
    struct Snapshot {std::weak_ptr<ef::Data> source;Bound bound;};
    std::map<std::tuple<const ef::Data *,uint64_t,size_t,size_t,size_t,bool>,Snapshot> snapshots;
    struct Replacement {
        u32 binding;
        VkDescriptorType type;
        VkDescriptorBufferInfo buffer{};
        VkDescriptorImageInfo image{};
        uint64_t gameSerial{};
        VkBufferView texel{};
        bool operator==(const Replacement &b) const {
            return binding==b.binding && type==b.type && texel==b.texel && buffer.buffer==b.buffer.buffer &&
                buffer.offset==b.buffer.offset && buffer.range==b.buffer.range && gameSerial==b.gameSerial &&
                image.imageView==b.image.imageView && image.imageLayout==b.image.imageLayout &&
                image.sampler==b.image.sampler;
        }
    };
    struct Bank {
        VkDescriptorPool pool{};
        u32 remaining{};
        uint8_t next{},last{}; // FIFO replacement and last successful lookup
        struct Built {
            uint64_t version{};
            VkDescriptorSet set{};
            std::vector<Replacement> replacements;
        };
        // Characters alternate within a pass while each keeps its palette.
        std::array<Built,8> built;
    };
    struct Effects {
        std::shared_ptr<const std::array<float,1024>> params;
        std::array<float,4> shift{};
        std::array<VkImageView,3> views{};
        VkDescriptorSet set{};
        u32 customMask{},maskRule{};
        std::shared_ptr<const ef::DrawEdits> edits;
    } effects;
    std::vector<Replacement> scratch;
    std::unordered_map<VkDescriptorSetLayout,Bank> setPools;
    std::vector<std::shared_ptr<void>> pins;
    // Repeated mesh, texture and layout references need just one strong
    // owner per recording. Hints are indices, never pointers into a vector.
    // Explicit replay tickets still append, preserving their pin indices.
    std::array<u32,64> recentPins{};
    template<class P> void pin(P &&p) {
        auto &index=recentPins[(reinterpret_cast<uintptr_t>(p.get())>>5)%recentPins.size()];
        if (index<pins.size()) {
            const auto &held=pins[index];
            if (held.get()==p.get() && !held.owner_before(p) && !p.owner_before(held)) return;
        }
        index=u32(pins.size());
        pins.emplace_back(std::forward<P>(p));
    }
    std::vector<Page> pages;
    // Short records in a large binding whose tail has to read as zero. Every
    // slot of such a page has one size, whatever order the draws arrive in.
    // Only the last record has to be cleared, not the whole binding.
    std::vector<Page> windows;
    std::vector<std::pair<size_t,size_t>> freeWindow; // slot size, first page with room
    const Page *page(VkBuffer buffer) const {
        for (const auto *list:{&pages,&windows}) for (const auto &p:*list) if (p.buffer==buffer) return &p;
        return nullptr;
    }
    std::map<std::tuple<VkBuffer,VkDeviceSize,VkDeviceSize,VkFormat,uint64_t>,VkBufferView> texelViews;
    std::vector<VkDescriptorPool> descriptors;
};

void reset_recording(VkCommandBuffer cmd,bool free);
Bound stream(VkCommandBuffer cmd,std::span<const unsigned char> data,size_t minimum=0,bool compare=false,
             std::span<const uint64_t> names={});
Bound snapshot(VkCommandBuffer cmd,const ef::View &v,size_t minimum=0,bool readOnly=true);
} // namespace ef::vk
