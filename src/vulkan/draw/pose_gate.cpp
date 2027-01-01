#include "vulkan/runtime_state.h"
#include "packet.h"
#include <algorithm>
#include <cstring>

namespace ef::vk {
namespace {
using Args=VkDrawIndexedIndirectCommand;
unsigned char *mapping(VkCommandBuffer cmd,Bound bound) {
    const auto *page=bound.buffer?rt->recordings.at(cmd).page(bound.buffer):nullptr;
    return page?page->ptr+bound.offset:nullptr;
}
}

std::optional<Bound> PoseUploads::bind(VkCommandBuffer cmd,const View &v,size_t minimum,bool readOnly) {
    if (!v.data || !v.data->bytes) return std::nullopt;
    auto *storage=v.data->bytes.get();
    if (std::none_of(waits.begin(),waits.end(),[&](const auto &w){return w.target.get()==storage;}))
        return std::nullopt;
    const auto bytes=v.read();
    if (!readOnly || v.offset || bytes.size()!=storage->size()) return Bound{};
    for (auto &upload:uploads) if (upload.source==storage)
        return minimum<=upload.bytes?upload.bound:Bound{};

    // The tracked written prefix must include every future patch, even
    // when the initial snapshot ends in a large all-zero tail.
    size_t end=std::min(v.data->zeroFrom,bytes.size());
    for (const auto &w:waits) if (w.target.get()==storage) {
        const auto last=w.destination+((w.missing&2)?w.span:0);
        if (last>bytes.size() || w.bytes>bytes.size()-last) return Bound{};
        end=std::max(end,last+w.bytes);
    }
    const auto capacity=std::max(minimum,bytes.size());
    auto buffer=stream(cmd,bytes.first(end),capacity,false);
    auto *ptr=mapping(cmd,buffer);
    if (!ptr) return Bound{};
    for (const auto &w:waits) if (w.target.get()==storage)
        gate.patches.push_back({w.ticket,ptr+w.destination,w.source,w.span,w.bytes,w.missing,w.missing,w.recipe});
    uploads.push_back({storage,capacity,buffer});
    return buffer;
}

std::optional<Bound> PoseUploads::arm(VkCommandBuffer cmd,PoseGates &pass,const DrawArgs &game,std::span<BatchDraw> batch) {
    if (!pass.active || game.vertices || game.start || !game.instances || !game.count ||
        batch.empty() || gate.patches.size()!=waits.size() || !api.CmdDrawIndexedIndirect) return {};
    // Each command contains one indexed draw with firstInstance=0. Neither
    // multiDrawIndirect nor drawIndirectFirstInstance is required.
    std::vector<Args> args;
    args.reserve(batch.size()+1);
    // The batch starts visible if it may keep an old pose. A later arrival
    // still reaches the same unsubmitted bytes before the queue reads them.
    args.push_back({game.count,keep?0u:game.instances,game.first,game.base,0});
    for (const auto &draw:batch) {
        if (draw.nonIndexed || draw.start || !draw.instances) return {};
        args.push_back({draw.draw.count,keep?draw.instances:0u,draw.draw.first,draw.draw.base,0});
        gate.instances.push_back(draw.instances);
    }
    auto bound=stream(cmd,{reinterpret_cast<const unsigned char *>(args.data()),args.size()*sizeof(Args)});
    gate.args=mapping(cmd,bound);
    if (!gate.args) return {};
    pass.pending.push_back(std::move(gate));
    ++rt->metrics.poseDeferred;
    for (size_t i=0;i<batch.size();++i)
        batch[i].indirect={bound.buffer,bound.offset+(i+1)*sizeof(Args)};
    return bound;
}

// The lanes of a computed palette wait for several components, one patch
// each. The last of them has all rows.
bool PoseGates::Pending::compute(const Patch &patch,const rig::PoseArrival &source) const {
    u32 lanes=0;
    for (const auto &p:patches) if (p.recipe==patch.recipe && p.dest==patch.dest) {
        if (p.missing) return true;
        lanes|=p.lanes;
    }
    const auto bytes=source.palette.read();
    for (u32 i=0;i<2;++i) if ((lanes&(1u<<i)) &&
        !patch.recipe->write(bytes,source.revision,i,{patch.dest+i*patch.span,patch.bytes})) return false;
    return true;
}

bool PoseGates::Pending::accept(const rig::PoseArrival &source) {
    bool ready=true;
    for (auto &p:patches) {
        if (p.recipe) {
            if (p.token==source.ticket && (p.missing&source.written)) {
                p.missing&=~source.written;
                // An unusable pose leaves the original draw in place for good.
                if (!p.missing && !compute(p,source)) p.missing=~0u;
            }
        } else if (p.token==source.ticket && (p.missing&source.written)) {
            auto bytes=source.palette.read();
            for (u32 i=0;i<2;++i) if (p.missing&source.written&(1u<<i)) {
                auto offset=p.src+i*p.span;
                if (offset>bytes.size() || p.bytes>bytes.size()-offset) continue;
                std::memcpy(p.dest+i*p.span,bytes.data()+offset,p.bytes);
                p.missing&=~(1u<<i);
            }
        }
        if (p.missing) ready=false;
    }
    if (!ready) return false;
    // Publish the entire batch at once, before the command buffer can
    // leave recording. Never read back the write-combined argument page.
    auto counts=args+offsetof(Args,instanceCount);
    const u32 zero=0;
    std::memcpy(counts,&zero,sizeof(zero));
    for (size_t i=0;i<instances.size();++i)
        std::memcpy(counts+(i+1)*sizeof(Args),&instances[i],sizeof(u32));
    return true;
}

void PoseGates::publish(const rig::PoseLinks &links) {
    for (const auto &source:links.arrivals) {
        auto activated=std::erase_if(pending,[&](Pending &gate){return gate.accept(source);});
        if (!activated) continue;
        rt->metrics.poseActivated+=activated;
        rt->metrics.replaced+=activated;
    }
}
} // namespace ef::vk
