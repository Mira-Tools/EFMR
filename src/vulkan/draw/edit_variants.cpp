#include "edit_variants.h"
#include "pipeline_recipe.h"
#include "variant_build.h"
#include "variant_warmup.h"
#include "shader/camera_fade.h"
#include "script/scripts.h"
#include "vulkan/runtime_state.h"

namespace ef::vk {
namespace {
using Mode=FragmentMode;
constexpr u32 none=UINT32_MAX;
bool masked(Mode mode) {return mode==Mode::Cutout || mode==Mode::MaskedGlow || mode==Mode::TranslucentShadow;}
bool lit(Mode mode) {return mode==Mode::Glow || mode==Mode::MaskedGlow;}

std::shared_ptr<GraphicsShader> stage(const PipelineRecipe &recipe,VkShaderStageFlagBits which) {
    const auto &info=recipe.snapshot.info;
    for (u32 i=0;i<info.stageCount;++i) if (info.pStages[i].stage==which) return recipe.sources[i];
    return {};
}
// The attribute that starts the first stream: the mesh at rest, in front of
// every pose. Each pass reads it, whatever else it does.
u32 rest_position(const GraphicsPipeline &g) {
    const auto *input=g.recipe->snapshot.info.pVertexInputState;
    if (!input || input->pNext) return none;
    for (const auto &a:std::span(input->pVertexAttributeDescriptions,input->vertexAttributeDescriptionCount))
        if (!a.binding && !a.offset && a.location<g.vs.inputFormat.size() &&
            (a.format==VK_FORMAT_R32G32B32_SFLOAT || a.format==VK_FORMAT_R32G32B32A32_SFLOAT) &&
            (g.vs.inputFormat[a.location]==VK_FORMAT_R32G32B32_SFLOAT ||
             g.vs.inputFormat[a.location]==VK_FORMAT_R32G32B32A32_SFLOAT)) return a.location;
    return none;
}
// A varying that neither stage uses. Zero may become UV0 for a mask.
u32 free_location(const GraphicsPipeline &g) {
    if (g.vs.complexIO || g.ps.complexIO || !g.vs.position) return 0;
    for (u32 i=u32(g.vs.outputFormat.size())-1;i;--i) if (!g.vs.outputFormat[i] && !g.ps.inputFormat[i]) return i;
    return 0;
}
}

std::optional<EditKey> edit_key(GraphicsPipeline &g,const Input &in,const DrawEdits &edits,Mode mode,bool wide,bool rain,bool noFade) {
    if (!g.recipe || !g.layout || !g.layout->extended || !g.fixed || !g.perVertex[0]) return {};
    EditKey key{mode,wide,rain};
    const bool derived=masked(mode) && g.recipe->depthFragment;
    // Location zero holds UV0 wherever the runtime reads a map with it. A
    // wider varying elsewhere can hold something else.
    const bool uv=derived || (g.ps.uv0 && (g.ps.inputFormat[0]==VK_FORMAT_R32G32_SFLOAT ||
                                           g.ps.outputs==3 || g.ps.outputs==31));
    const auto want=[&](unsigned row) {return (edits.moved>>row&1)!=0;};
    if (want(0) && uv) key.moved|=1;
    for (unsigned i=0;i<3;++i) {
        const auto slot=in.materials[i];
        if (!want(1+i) || slot<0 || slot>=128 || size_t(slot)>=g.ps.t.size() || !g.ps.t[slot].sampled2D) continue;
        key.moved|=uint8_t(1u<<(1+i));
        key.textures[i]=int8_t(slot);
    }
    if (want(4) && lit(mode)) key.moved|=1u<<4;
    if (want(5) && masked(mode)) key.moved|=1u<<5;
    if (edits.dissolve && rest_position(g)!=none && free_location(g)) {
        key.dissolve=true;
        // Only the lit pass of the game shows light. The others are cut.
        key.edge=edits.edge && g.ps.outputs==3 && g.ps.color0;
    }
    if (!key.moved && !key.dissolve) return {};
    if (noFade && !derived && mode!=Mode::TranslucentShadow && g.pixelSource &&
        (g.ps.outputs==3 || g.ps.outputs==31 || g.ps.cameraFade)) {
        auto &operand=g.pixelSource->fadeOperand;
        if (!operand) operand=camera_fade_operand(g.pixelSource->original);
        key.noFade=*operand!=0;
    }
    return key;
}

std::optional<EditSource> edit_source(const GraphicsPipeline &g,const EditKey &key) {
    EditSource s{g.recipe,g.layout};
    // A replaced stage drops its specialization.
    const auto &info=g.recipe->snapshot.info;
    for (const auto &item:std::span(info.pStages,info.stageCount))
        if (item.pSpecializationInfo || std::string_view(item.pName)!="main") return {};
    s.key=key;
    s.stride=g.stride[2];
    const bool derived=masked(key.mode) && g.recipe->depthFragment;
    s.pixel=derived?g.recipe->depthFragment:g.pixelSource;
    s.vertex=derived && g.recipe->depthVertex?g.recipe->depthVertex:stage(*g.recipe,VK_SHADER_STAGE_VERTEX_BIT);
    if (!s.vertex || s.vertex->original.empty() || (s.pixel && s.pixel->original.empty())) return {};
    if (s.pixel) s.fade=s.pixel->fadeOperand;
    auto &edit=s.edit;
    edit.set=g.layout->extras;
    edit.offset=edit_offset(key.mode);
    edit.uv0=key.moved&1;
    edit.glow=key.moved>>4&1;
    edit.cutout=key.moved>>5&1;
    for (size_t i=0;i<key.textures.size();++i) if (key.textures[i]>=0) {
        const auto &slot=g.ps.t[key.textures[i]];
        edit.textures[i]={slot.set,slot.binding};
    }
    edit.dissolve=key.dissolve;
    edit.edge=key.edge;
    if (key.dissolve) {
        s.position=rest_position(g);
        edit.location=free_location(g);
    }
    return s;
}

EditProgram edit_program(const EditSource &s,std::string &error,const Interface *ps,const std::vector<ShaderRule> *rules) {
    EditProgram out;
    const auto &key=s.key;
    auto words=s.pixel?s.pixel->original:empty_fragment();
    if (key.mode!=Mode::NoFade || key.noFade) {
        if (!s.pixel) return {};
        auto fade=s.fade;
        words=variant_fragment(*s.pixel,s.edit.set,key.mode,key.rain,key.noFade,fade,error,ps,rules).words;
    }
    if (words.empty() || (words=edit_fragment(words,s.edit,error)).empty()) return {};
    // A mask in a pass of depth alone can already come with its own.
    if (key.dissolve) {
        out.vertex=expose_position(s.vertex->original,s.position,s.edit.location,error);
        if (out.vertex.empty()) return {};
    } else if (s.vertex!=stage(*s.recipe,VK_SHADER_STAGE_VERTEX_BIT)) out.vertex=s.vertex->original;
    out.pixel=std::move(words);
    return out;
}

namespace {
std::shared_ptr<CustomPipeline> own(VkPipeline pipeline) {
    if (!pipeline) return {};
    auto owner=std::make_shared<CustomPipeline>();
    owner->device=rt->device;
    owner->pipeline=pipeline;
    return owner;
}
VkPipeline build(GraphicsPipeline &g,const EditKey &key) {
    const auto source=edit_source(g,key);
    if (!source) return {};
    std::string error;
    const auto program=edit_program(*source,error,&g.ps,key.mode==Mode::Script?&rt->scripts.shader_rules():nullptr);
    if (program.pixel.empty()) {
        if (!error.empty() && ++rt->metrics.patchFailed<=10) rt->log<<"Draw edit: "<<error.substr(0,220)<<std::endl;
        return {};
    }
    PipelineOverrides custom;
    custom.extra=1;
    custom.edit=true;
    if (!(custom.ps=variant_module(program.pixel)) ||
        (!program.vertex.empty() && !(custom.vs=variant_module(program.vertex)))) return {};
    return build_variant(g,g.recipe->snapshot.info,nullptr,key.wide,nullptr,false,false,&custom);
}
}

std::shared_ptr<CustomPipeline> edit_pipeline(GraphicsPipeline &g,const EditKey &key) {
    auto &entry=g.edits[key];
    if (!entry.settled) {
        Timing::Measure timer{rt->metrics.variantFirstUse,&rt->metrics.currentPipelines.firstUse};
        entry.settled=true;
        entry.pipeline=own(take_warmed(entry.warm));
        if (!entry.pipeline) entry.pipeline=own(build(g,key));
    }
    return entry.pipeline;
}

void warm_edit(GraphicsPipeline &g,const EditKey &key) {
    // ShaderRegex variants read rules that a reload can replace.
    if (key.mode==Mode::Script) return;
    auto &entry=g.edits[key];
    if (entry.settled) return;
    if (entry.warm) {
        // Claim it at once. The worker drops what nobody takes for long.
        const auto state=warm_state(entry.warm);
        if (state==WarmState::Pending) return;
        entry.pipeline=own(take_warmed(entry.warm));
        entry.settled=state!=WarmState::Lost;
        return;
    }
    if (rt->frame<entry.retry) return;
    entry.retry=rt->frame+20;
    if (auto source=edit_source(g,key)) entry.warm=warm_program(std::move(*source));
    else entry.settled=true;
}
} // namespace ef::vk
