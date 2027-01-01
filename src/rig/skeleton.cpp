#include "skeleton.h"
#include "bind_correction.h"
#include "prop.h"
#include "weighted.h"
#include "efmi/core_kernels.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace ef::rig {
namespace {
constexpr u32 rowsPerBone=3, rowBytes=16, implicitBones=512;
constexpr u32 implicitRows=implicitBones*rowsPerBone;
constexpr u32 maxRows=256u*1024*1024/rowBytes; // Same buffer limit as the script VM.

bool prepare(Layout &layout) {
    std::vector<bool> assigned(layout.bones);
    for (auto &part:layout.components) {
        if (!part.count || part.offset>=layout.bones || part.count>layout.bones-part.offset ||
            part.remaps.empty()) return false;
        for (u32 i=part.offset;i<part.offset+part.count;++i) {
            if (assigned[i]) return false;
            assigned[i]=true;
        }
        if (!prepare_corrections(part)) return false;
        for (auto &view:part.remaps) {
            if (!view.data) {
                // The VM represents an explicit null binding with original=-2.
                if (view.original>=0 || view.offset || view.length) return false;
                view={};
                continue;
            }
            const auto &data=*view.data;
            if (data.image) return false;
            const auto width=data.format=="r8_uint"?1u:data.format=="r16_uint"?2u:
                data.format=="r32_uint"?4u:data.format.empty() && data.stride==2?2u:
                data.format.empty() && data.stride==4?4u:0u;
            if (!width || (data.stride && data.stride!=width)) return false;
            // Snapshot the immutable mapping once. A mapped view must never
            // outlive the draw that supplied it.
            view=view.copy();
            if (!view.data || view.size()/width<part.count) return false;
        }
    }
    return true;
}

struct Borrowed {
    Compute &cs;
    ~Borrowed() {cs.cb[0]={};cs.inputs[0]={};}
};
}

struct Skeleton::State {
    struct Last {
        uint64_t frame{};
        u32 current=UINT32_MAX,history=UINT32_MAX;
        float currentScale=1,historyScale=1;
    };
    Layout layout;
    std::vector<Last> last;
    std::vector<uint64_t> revisions;
    uint64_t serial{};
    Compute cs;
    PaletteSpare spare;
    std::unique_ptr<WeightedPalette> weighted;
    // Every draw binds a version of the whole palette, but few scenes fill
    // more than the first of its slots. Hold as many as have been in use.
    u32 capacity{};
    static size_t size(const Layout &layout,u32 slots) {
        return (implicitRows+2ull*slots*layout.bones*rowsPerBone)*rowBytes;
    }
    void reserve(u32 slot) {
        if (slot<capacity) return;
        capacity=std::min(layout.slots,std::bit_ceil(slot+1));
        auto &data=*cs.uav[0].data;
        const auto used=data.zeroFrom;
        const auto names=data.blocks;
        auto next=std::make_shared<Bytes>(size(layout,capacity));
        std::memcpy(next->data(),data.bytes->data(),std::min(used,data.bytes->size()));
        data.before_write();
        data.bytes=std::move(next);
        data.zeroFrom=used;
        data.blocks=names;
        spare={};
    }
};

Skeleton::Skeleton()=default;
Skeleton::~Skeleton()=default;
Skeleton::Skeleton(Skeleton &&) noexcept=default;
Skeleton &Skeleton::operator=(Skeleton &&) noexcept=default;

bool Skeleton::reset(Layout layout) {
    if (!layout.bones || !layout.slots ||
        uint64_t(layout.bones)*layout.slots>(maxRows-implicitRows)/(2*rowsPerBone)) return false;
    auto next=std::make_unique<State>();
    if (!layout.weights.empty()) {
        next->weighted=std::make_unique<WeightedPalette>();
        if (!next->weighted->prepare(layout)) return false;
        layout.weights.clear();
    } else if (layout.components.empty() || !prepare(layout)) return false;
    next->last.resize(layout.components.size()*layout.slots);
    next->revisions.resize(layout.slots);
    next->capacity=std::min(layout.slots,std::max(2u,65536u/(2*layout.bones*rowsPerBone*rowBytes)));
    auto &cs=next->cs;
    auto data=std::make_shared<Data>();
    data->stride=rowBytes;
    data->bytes=std::make_shared<Bytes>(State::size(layout,next->capacity));
    data->zeroFrom=0;
    cs.uav[0]={std::move(data)};
    cs.groups={implicitBones/64,1,1};
    if (!core_dispatch(CoreKernel::InitializeBones,cs)) return false;
    next->layout=std::move(layout);
    state=std::move(next);
    return true;
}

void Skeleton::clear_slot(u32 slot) {
    if (!state || slot>=state->layout.slots) return;
    state->reserve(slot);
    auto &view=state->cs.uav[0];
    auto &layout=state->layout;
    const auto bytes=2ull*layout.bones*rowsPerBone*rowBytes;
    const auto begin=implicitRows*rowBytes+slot*bytes;
    const auto prior=view.data->zeroFrom;
    BlockNames names(view.data->blocks,prior);
    names.touch(begin,bytes);
    recycle_palette(*view.data,state->spare);
    auto data=view.write();
    std::fill_n(data.data()+begin,bytes,0);
    view.data->zeroFrom=prior;
    view.data->blocks=names.finish();
    state->revisions[slot]=++state->serial;
    if (state->weighted) state->weighted->clear(slot);
    for (size_t i=slot;i<state->last.size();i+=layout.slots) state->last[i]={};
}

Selection Skeleton::selected(uint64_t frame,u32 slot,u32 component) const {
    if (!state || slot>=state->layout.slots) return {};
    if (state->weighted) return state->weighted->selected(frame,slot,component);
    if (component>=state->layout.components.size()) return {};
    const auto &last=state->last[size_t(component)*state->layout.slots+slot];
    const auto best=std::min(last.current,last.history);
    if (last.frame!=frame || best==UINT32_MAX) return {};
    const auto span=state->layout.bones*rowsPerBone;
    const auto base=implicitRows+2*span*slot;
    return {Status::Reused,{},base,base+span,best,last.current,last.history,0,last.currentScale,last.historyScale};
}

Selection Skeleton::update(const Input &in) {
    if (!state) return {Status::Fallback,"no-layout"};
    const auto &layout=state->layout;
    if (!in.slot || *in.slot>=layout.slots) return {Status::Fallback,"unknown-instance"};
    if (!std::isfinite(in.scale)) return {Status::Fallback,"invalid-scale"};
    const bool isRolling=in.source==Source::Rolling;
    if (!isRolling && in.source!=Source::Constant) return {Status::Fallback,"unknown-source"};
    if (!in.config.data || in.config.data->image) return {Status::Fallback,"missing-config"};
    auto config=in.config;
    if (isRolling) {
        if ((!in.matrices.data && !state->weighted) || (in.matrices.data && in.matrices.data->image))
            return {Status::Fallback,"missing-source"};
        if (in.matrices.data && in.matrices.data->stride && in.matrices.data->stride!=rowBytes)
            return {Status::Fallback,"source-stride"};
        const auto start=size_t(in.drawIndex)*InstanceWindow::size;
        const auto length=config.size();
        if (start>=length || start>SIZE_MAX-config.offset) return {Status::Fallback,"instance-range"};
        config.offset+=start;
        config.length=std::min(length-start,InstanceWindow::size);
    }
    // Even a reused pose needs a valid config for the per-instance override.
    if (config.size()<(isRolling?22u:3u)*sizeof(u32)) return {Status::Fallback,"config-range"};
    state->reserve(*in.slot);

    if (state->weighted) {
        if (!isRolling || config.size()<InstanceWindow::size) return {Status::Fallback,"weighted-config"};
        auto &cs=state->cs;
        Borrowed borrowed{cs};
        cs.cb[0]=std::move(config);
        cs.inputs[0]=in.matrices;
        return state->weighted->update(layout,in,cs,state->spare);
    }
    if (in.component>=layout.components.size()) return {Status::Fallback,"unknown-component"};
    const auto &part=layout.components[in.component];
    if (in.lod>=part.remaps.size()) return {Status::Fallback,"unknown-lod"};
    const u32 poseRows=layout.bones*rowsPerBone;
    const u32 base=implicitRows+2*poseRows*(*in.slot);
    auto &last=state->last[size_t(in.component)*layout.slots+*in.slot];
    // Current and previous matrices can arrive in separate passes. A
    // complete fine pose must survive a coarse history-only update.
    BoneImport selection;
    selection.spare=&state->spare;
    if (last.frame==in.frame) {
        if (last.current<=in.lod) selection.requested&=~1u;
        if (last.history<=in.lod) selection.requested&=~2u;
        // The slot is cleared on owner changes. Never borrow a previous
        // frame, a different component, or an incomplete scaled pair.
        selection.keepPrior=isRolling && last.current!=UINT32_MAX && last.history!=UINT32_MAX &&
            last.currentScale==in.scale && last.historyScale==in.scale;
    }
    if (!selection.requested) return selected(in.frame,*in.slot,in.component);

    // The existing CPU importer checks both sources, all remap indices and
    // both targets before the first write. Never cache a failed upgrade.
    auto &cs=state->cs;
    Borrowed borrowed{cs};
    cs.cb[0]=std::move(config);
    if (isRolling) cs.inputs[0]=in.matrices;
    cs.inputs[1]=part.remaps[in.lod];
    cs.groups={(part.count+63)/64,1,1};
    cs.params[0]=float(part.offset);
    cs.params[1]=float(part.count);
    cs.params[2]=cs.inputs[1].data?1.f:0.f;
    cs.params[3]=in.scale;
    cs.params[4]=isRolling?5.f:0.f;
    cs.params[5]=float(base);
    cs.params[6]=float(poseRows);
    std::string_view reason;
    if (!core_dispatch(isRolling?CoreKernel::ImportRolling:CoreKernel::ImportConstant,cs,in.window,&reason,&selection)) {
        Selection failure{Status::Fallback,reason.empty()?"bone-import":reason};
        failure.shortSource=selection.shortSource;
        return failure;
    }
    if (!selection.written) {
        if (selection.requested!=3) {
            auto existing=selected(in.frame,*in.slot,in.component);
            existing.shortSource=selection.shortSource;
            return existing;
        }
        return {Status::Fallback,"implicit-poses"};
    }
    if (!part.corrections.empty())
        correct_bind(part,in.lod,*cs.uav[0].data->bytes,base,poseRows,selection.written);
    state->revisions[*in.slot]=++state->serial;
    if (!in.props.empty()) {
        auto &data=*cs.uav[0].data;
        data.zeroFrom=std::max(data.zeroFrom,pose_props(in.props,part,*data.bytes,base,poseRows,selection.written));
        // Their rows lie outside the component that the import has named.
        BlockNames names(data.blocks,data.zeroFrom);
        for (const auto &prop:in.props) for (u32 side=0;side<2;++side)
            names.touch((size_t(base)+side*poseRows+size_t(prop.bone)*3)*rowBytes,rowsPerBone*rowBytes);
        data.blocks=names.finish();
    }
    if (last.frame!=in.frame) last={in.frame};
    if (selection.written&1) {last.current=in.lod;last.currentScale=in.scale;}
    if (selection.written&2) {last.history=in.lod;last.historyScale=in.scale;}
    auto result=selected(in.frame,*in.slot,in.component);
    result.status=Status::Imported;
    result.written=selection.written;
    result.shortSource=selection.shortSource;
    return result;
}

uint64_t Skeleton::revision(u32 slot) const {
    return state && slot<state->revisions.size()?state->revisions[slot]:0;
}

View Skeleton::record() const {
    return state?state->cs.uav[0].record():View{};
}
}
