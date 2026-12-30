#pragma once
#include "efmi/resources.h"
#include <unordered_map>

namespace ef {
// The active generation follows the immutable file lifetime in the VM.
// After a reload compare the next VM's actual bytes before reusing the
// allocation and its index bounds. No file access on normal frame hits.
template<class Upload>
class FileMeshes {
    struct Entry {
        std::shared_ptr<const Bytes> source;
        std::shared_ptr<Upload> gpu;
    };
    // Many meshes share a long directory prefix. Hash the path once on
    // a resident lookup instead of comparing its components at each level.
    using Table=std::unordered_map<std::filesystem::path,Entry>;
    Table current,previous;
    // Current entries pin the byte storage and remain address-stable on
    // rehash. Both index and vertex uploads have the same Vulkan usage.
    using Item=typename Table::value_type;
    std::unordered_map<const Bytes *,const Item *> sources;
    u32 reloadFrame{};
public:
    uint64_t reused{},savedBytes{},uploaded{},changed{},shared{},sharedBytes{};

    const std::shared_ptr<Upload> &get(Data &data,auto create) {
        static const std::shared_ptr<Upload> empty;
        if (data.file.empty() || data.revision || data.mapped || data.image) return empty;
        // Bytes are owned by the table. A matching name also preserves the
        // per-path rule if another declaration later loads different bytes.
        // Comparing native strings avoids rehashing a long path per stream.
        if (data.bytes) {
            const auto same=sources.find(data.bytes.get());
            if (same!=sources.end() && same->second->first.native()==data.file.native())
                return same->second->second.gpu;
        }
        auto &item=*current.try_emplace(data.file).first;
        auto &entry=item.second;
        if (entry.gpu) return entry.gpu;
        if (!data.load()) return empty;
        if (auto same=sources.find(data.bytes.get());same!=sources.end()) {
            entry=same->second->second;
            previous.erase(data.file);
            ++shared;
            sharedBytes+=data.bytes->size();
            return entry.gpu;
        }
        if (auto it=previous.find(data.file);it!=previous.end()) {
            auto &old=it->second;
            if (old.gpu && old.source && (old.source==data.bytes || *old.source==*data.bytes)) {
                entry={data.bytes,std::move(old.gpu)};
                ++reused;
                savedBytes+=data.bytes->size();
            } else ++changed;
            previous.erase(it);
        }
        if (!entry.gpu) {
            auto gpu=create(data);
            if (!gpu) return empty;
            entry={data.bytes,std::move(gpu)};
            uploaded+=data.bytes->size();
        }
        sources.emplace(data.bytes.get(),&item);
        return entry.gpu;
    }

    void reload(u32 frame) {
        // At most one retired generation. Existing recordings pin their
        // buffers independently, even if the file is removed on disk.
        sources.clear();
        previous.clear();
        previous.swap(current);
        reloadFrame=frame;
    }
    void expire(u32 frame,bool pressure) {
        if (previous.empty() || (!pressure && frame-reloadFrame<120)) return;
        for (unsigned n=pressure?16:4;n && !previous.empty();--n) previous.erase(previous.begin());
    }
    void clear() {
        sources.clear();current.clear();previous.clear();
        reused=savedBytes=uploaded=changed=shared=sharedBytes=0;
    }
};
} // namespace ef
