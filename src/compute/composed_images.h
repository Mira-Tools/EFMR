#pragma once
#include "vulkan/resources/images.h"
#include <algorithm>
#include <memory>
#include <vector>

namespace ef {
// Wardrobe scripts compose their layers into writable images. No file can
// reproduce the result, so an idle image keeps its pixels in system memory
// and returns to the graphics card on its next use.
class ComposedImages {
    static constexpr uint64_t MiB=1ull<<20;
    std::vector<std::weak_ptr<Texture>> images;
    std::vector<std::weak_ptr<Texture>> cold;
    uint64_t remaining{},room{};
public:
    static constexpr uint64_t minimum=MiB;
    // A menu or map can cover the squad for a while. Its images should not
    // have to come back the moment it closes.
    static constexpr uint64_t pressureMs=60'000,idleMs=180'000;
    struct Totals {uint64_t bytes{},parkedBytes{};u32 images{},parked{};};
    uint64_t parks{},restores{},restoreNs{},longestRestoreNs{};

    void add(const std::shared_ptr<Texture> &t) {images.push_back(t);}
    Totals totals() const {
        Totals result;
        for (const auto &item:images) if (const auto t=item.lock()) {
            if (t->resident()) {++result.images;result.bytes+=t->allocation;}
            else {++result.parked;result.parkedBytes+=t->parked.bytes;}
        }
        return result;
    }
    // Pending bytes are file images already due for release. They cost no
    // system memory, so only the rest of the shortage is moved. Available
    // system memory limits both rules.
    void budget(uint64_t now,uint64_t usage,uint64_t limit,uint64_t pending,uint64_t available) {
        cold.clear();
        remaining=0;
        room=available;
        std::erase_if(images,[](const auto &t){return t.expired();});
        if (!limit || images.empty()) return;
        const auto target=limit-std::min<uint64_t>(limit/10,1024*MiB);
        const auto shortage=usage>target?usage-target:0;
        remaining=shortage>pending?shortage-pending:0;
        // Nothing gains from moving images while half the card is free.
        if (!remaining && usage<=limit/2) return;
        const auto unused=remaining?pressureMs:idleMs;
        std::vector<std::shared_ptr<Texture>> found;
        for (const auto &item:images)
            if (auto t=item.lock(); t && idle(*t,now,unused)) found.push_back(std::move(t));
        std::sort(found.begin(),found.end(),[](const auto &a,const auto &b){return a->lastSampleMs>b->lastSampleMs;});
        cold.assign(found.begin(),found.end());
    }
    static bool idle(const Texture &t,uint64_t now,uint64_t unused) {
        return t.resident() && !t.leased() && now>=t.lastSampleMs && now-t.lastSampleMs>=unused;
    }
    // Storage was refused. Wait for the next budget sample.
    void postpone() {cold.clear();}
    // The least recently used image that still qualifies.
    std::shared_ptr<Texture> next(uint64_t now) {
        while (!cold.empty()) {
            auto t=cold.back().lock();
            cold.pop_back();
            if (!t || !idle(*t,now,remaining?pressureMs:idleMs) || t->allocation>room) continue;
            room-=t->allocation;
            remaining-=std::min(remaining,t->allocation);
            return t;
        }
        return {};
    }
};
} // namespace ef
