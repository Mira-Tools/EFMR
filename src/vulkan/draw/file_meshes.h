#pragma once
#include "efmi/file_version.h"
#include "efmi/resources.h"
#include <unordered_map>
#include <vector>

namespace ef {
// The active generation follows the immutable file lifetime in the VM.
// After a reload an unchanged file keeps its allocation and index bounds.
// No file access on normal frame hits.
template<class Upload>
class FileMeshes {
    struct Entry {
        // Proves after a reload that the upload is still the file. Without
        // a change journal the bytes themselves have to stay.
        FileVersion version;
        std::shared_ptr<const Bytes> source;
        std::shared_ptr<Upload> gpu;
        u32 used{};
    };
    // Many meshes share a long directory prefix. Hash the path once on
    // a resident lookup instead of comparing its components at each level.
    using Table=std::unordered_map<std::filesystem::path,Entry>;
    Table current,previous;
    // Current entries remain address-stable on rehash. Both index and
    // vertex uploads have the same Vulkan usage.
    using Item=typename Table::value_type;
    struct Source {
        std::weak_ptr<const Bytes> bytes; // The key could be reused by another allocation.
        Item *item;
    };
    std::unordered_map<const Bytes *,Source> sources;
    std::vector<Item *> order;
    size_t cursor{};
    uint64_t generation=1;
    u32 reloadFrame{},frame{};
    Item *same_bytes(const Data &data) {
        const auto it=sources.find(data.bytes.get());
        if (it==sources.end()) return nullptr;
        if (it->second.bytes.lock()==data.bytes && it->second.item->second.gpu) return it->second.item;
        sources.erase(it);
        return nullptr;
    }
public:
    // Frames without a use before memory pressure may drop an upload.
    static constexpr u32 idle=3600;
    uint64_t reused{},savedBytes{},uploaded{},changed{},shared{},sharedBytes{},dropped{};

    const std::shared_ptr<Upload> &get(Data &data,auto create) {
        static const std::shared_ptr<Upload> empty;
        if (data.file.empty() || data.revision || data.mapped || data.image) return empty;
        // An entry keeps the per-path rule if another declaration later
        // loads different bytes. Every view remembers its entry.
        auto *item=data.meshGeneration==generation?static_cast<Item *>(const_cast<void *>(data.mesh)):nullptr;
        if (!item) {
            const auto [it,added]=current.try_emplace(data.file);
            item=&*it;
            if (added) order.push_back(item);
            data.mesh=item;
            data.meshGeneration=generation;
        }
        auto &entry=item->second;
        entry.used=frame;
        if (entry.gpu) return entry.gpu;
        const auto version=file_version(data.file);
        if (auto it=previous.find(data.file);it!=previous.end()) {
            auto &old=it->second;
            const bool same=old.gpu && (old.version?version==old.version:
                old.source && data.load() && *old.source==*data.bytes);
            if (!same && !data.load()) return empty;
            if (same) {
                entry=std::move(old);
                entry.used=frame;
                ++reused;
                savedBytes+=entry.version?entry.version.size:entry.source->size();
            } else ++changed;
            previous.erase(it);
            if (same) return entry.gpu;
        }
        if (!data.load()) return empty;
        if (const auto *other=same_bytes(data)) {
            entry.gpu=other->second.gpu;
            ++shared;
            sharedBytes+=data.bytes->size();
        } else {
            entry.gpu=create(data);
            if (!entry.gpu) return empty;
            uploaded+=data.bytes->size();
            sources.insert_or_assign(data.bytes.get(),Source{data.bytes,item});
        }
        entry.version=version;
        if (!version) entry.source=data.bytes;
        return entry.gpu;
    }

    void reload(u32 now) {
        // At most one retired generation. Existing recordings pin their
        // buffers independently, even if the file is removed on disk.
        sources.clear();
        order.clear();
        previous.clear();
        previous.swap(current);
        ++generation;
        reloadFrame=frame=now;
    }
    void expire(u32 now,bool pressure) {
        frame=now;
        // Characters that left the scene can load their files again.
        if (pressure) for (unsigned n=std::min<size_t>(8,order.size());n;--n) {
            if (cursor>=order.size()) cursor=0;
            auto &entry=order[cursor++]->second;
            if (!entry.gpu || frame-entry.used<idle) continue;
            entry.gpu.reset();
            ++dropped;
            break;
        }
        if (previous.empty() || (!pressure && frame-reloadFrame<120)) return;
        for (unsigned n=pressure?16:4;n && !previous.empty();--n) previous.erase(previous.begin());
    }
    void clear() {
        sources.clear();order.clear();current.clear();previous.clear();
        ++generation;
        reused=savedBytes=uploaded=changed=shared=sharedBytes=dropped=0;
    }
};
} // namespace ef
