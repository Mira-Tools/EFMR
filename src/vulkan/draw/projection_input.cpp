#include "projection_input.h"
#include "variant_build.h"
#include "vulkan/runtime_state.h"
#include <algorithm>
#include <cstring>

namespace ef::vk {
namespace {
u32 attribute_width(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_UINT:case VK_FORMAT_R8G8B8A8_SNORM:
    case VK_FORMAT_R16G16_SFLOAT:case VK_FORMAT_R16G16_UNORM:case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:return 4;
    case VK_FORMAT_R16G16B16A16_UINT:case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R16G16B16A16_UNORM:case VK_FORMAT_R32G32_SFLOAT:return 8;
    case VK_FORMAT_R32G32B32_SFLOAT:return 12;
    case VK_FORMAT_R32G32B32A32_SFLOAT:return 16;
    default:return 0;
    }
}
}

bool ProjectionInput::prepare(const CommandState &state,const GraphicsPipeline &layout,const Input &input,
                              const DrawSlots &slots,const Draw &draw) {
    const auto &vs=layout.vs;
    if (!layout.recipe || !layout.fixed || !input.resolve || !input.knownTargets || !input.fullTargetViewport ||
        !input.depth || input.outputs!=3 || input.targetWidth<=0 || input.targetHeight<=0 ||
        input.instances!=1 || input.start || input.indirect || input.vertices || !draw.count || draw.base ||
        vs.stage!=VK_SHADER_STAGE_VERTEX_BIT || !vs.position || !vs.instanceIndex || vs.complexIO || vs.drawIndex ||
        vs.cb.size()<3 || vs.cb.size()>4 || !vs.cb[2].indexed || vs.t.size()!=1 ||
        vs.t[0].type!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || vs.t[0].stride!=16 ||
        vs.bindings.size()!=vs.cb.size()+1) return false;
    auto info=layout.recipe->snapshot.info;
    if (!info.pStages || info.stageCount!=2 || !info.pVertexInputState || !info.pInputAssemblyState ||
        info.pInputAssemblyState->topology!=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST ||
        info.pInputAssemblyState->primitiveRestartEnable) return false;
    vertexStage=info.pStages[0].stage==VK_SHADER_STAGE_VERTEX_BIT?0u:1u;
    const auto &stage=info.pStages[vertexStage];
    const auto &source=layout.recipe->sources[vertexStage];
    if (stage.stage!=VK_SHADER_STAGE_VERTEX_BIT || stage.flags || !stage.pName || !source ||
        !source->replayable || source->visibilityEdit || source->original.empty()) return false;

    const auto *original=info.pVertexInputState;
    if (!original->pVertexBindingDescriptions || !original->pVertexAttributeDescriptions ||
        original->vertexBindingDescriptionCount>4 || !original->vertexBindingDescriptionCount ||
        original->vertexAttributeDescriptionCount>16 || !original->vertexAttributeDescriptionCount) return false;
    WideVertexInput expanded;
    wide=slots.wideBlend && layout.blendOffset!=UINT32_MAX;
    if (wide) expanded.apply(info,layout.stride[2]);
    const auto &vertex=*info.pVertexInputState;
    bindings.assign(vertex.pVertexBindingDescriptions,vertex.pVertexBindingDescriptions+vertex.vertexBindingDescriptionCount);
    attributes.assign(vertex.pVertexAttributeDescriptions,vertex.pVertexAttributeDescriptions+vertex.vertexAttributeDescriptionCount);

    // The same effective strides as prepare_packet, including wide blend
    // indices. The original first vertex is preserved for VertexIndex.
    constexpr VkDeviceSize capacity=32ull<<20;
    const auto end=uint64_t(draw.first)+draw.count;
    if (end>UINT32_MAX) return false;
    for (auto &b:bindings) {
        const auto i=b.binding;
        if (i>=4 || strides[i] || !layout.perVertex[i] || !state.vb[i].buffer ||
            b.inputRate!=VK_VERTEX_INPUT_RATE_VERTEX) return false;
        auto v=slots.vb[i];
        if (!v.data || v.original>=0 || v.data->mapped || v.data->image) return false;
        const auto src=v.data->sourceStride?v.data->sourceStride:v.data->stride;
        if (layout.dynamicStride) {
            if (!state.dynamicStride[i] || !state.bindVertices2 || state.strides[i]>2048) return false;
            const auto game=u32(state.strides[i]);
            b.stride=src>4?src:i==2 && wide?(game==4?8:16):game;
        }
        if (!b.stride || b.stride>2048 || !src) return false;
        if (src!=b.stride && src!=4) {
            if (i!=1 && i!=2) return false;
            v=v.repack(b.stride);
            if (!v.data) return false;
        }
        const auto bytes=v.read();
        const auto length=end*b.stride;
        size=(size+15)&~VkDeviceSize(15);
        if (length>bytes.size() || size+length>capacity) return false;
        strides[i]=b.stride;offsets[i]=size;
        // No need to copy the unused prefix of a high-index submesh.
        const auto first=size_t(draw.first)*b.stride;
        slices.push_back({v,size+first,length-first,bytes.subspan(first,size_t(length-first))});
        size+=length;
    }
    std::bitset<16> locations;
    for (const auto &a:attributes) {
        const auto width=attribute_width(a.format);
        if (!width || a.location>=locations.size() || locations[a.location] || a.binding>=strides.size() ||
            a.offset>strides[a.binding] || width>strides[a.binding]-a.offset) return false;
        locations.set(a.location);
    }
    for (size_t i=0;i<vs.inputFormat.size();++i)
        if (vs.inputFormat[i] && !locations[i]) return false;

    // A game buffer is eligible only when the same recording can prove
    // its contents. In particular a GPU-writable buffer or a pending copy
    // cannot be borrowed by the private queue.
    auto append=[&](const Register &reg,bool uniform,u32 index) {
        if (!reg.readOnly || reg.descriptors!=1 || reg.set>=rt->maxSets || reg.set>=8) return false;
        if (uniform && (reg.type!=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || !reg.size || reg.size>65536)) return false;
        for (const auto &r:registers) if (r.set==reg.set && r.binding==reg.binding) return false;
        auto v=slots.get(uniform?DrawSlots::VertexConstants:DrawSlots::VertexViews,index);
        if (v.original==-2) return false;
        if (!v.data) v=input.resolve((uniform?"vs-cb":"vs-t")+std::to_string(index));
        if (!v.data || v.data->image || ((v.data->mapped || v.data->gameMemory) && !v.data->argumentSource)) return false;
        auto bytes=v.read();
        if (bytes.empty() || bytes.size()%16) return false;
        if (uniform && bytes.size()>reg.size) bytes=bytes.first(reg.size);
        // The regular renderer zero-extends an explicit, single-instance
        // 256-byte config to its uniform block. Never pad a missing mapping.
        if (uniform && bytes.size()<reg.size && (v.original>=0 || v.data->mapped ||
            index!=2 || bytes.size()!=InstanceWindow::size)) return false;
        const auto length=uniform?reg.size:bytes.size();
        const auto alignment=std::max<VkDeviceSize>(16,uniform?rt->uniformRefAlignment:rt->storageRefAlignment);
        size=(size+alignment-1)&~(alignment-1);
        if (length>capacity || size+length>capacity) return false;
        registers.push_back(reg);
        buffers.push_back({VK_NULL_HANDLE,size,length});
        slices.push_back({v,size,length,bytes});
        size+=length;
        return true;
    };
    for (u32 i=0;i<vs.cb.size();++i) if (!append(vs.cb[i],true,i)) return false;
    return append(vs.t.front(),false,0);
}

void ProjectionInput::copy(unsigned char *dst) const {
    for (const auto &s:slices) {
        if (s.owner.data->mapped) ef::copy_mapped(dst+s.offset,s.bytes.data(),s.bytes.size());
        else std::memcpy(dst+s.offset,s.bytes.data(),s.bytes.size());
        if (s.range>s.bytes.size()) std::memset(dst+s.offset+s.bytes.size(),0,size_t(s.range-s.bytes.size()));
    }
}
} // namespace ef::vk
