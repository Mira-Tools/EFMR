#include "edit_variants.h"
#include "pipeline_recipe.h"
#include "variant_build.h"
#include "shader/camera_fade.h"
#include "shader/draw_edits.h"
#include "script/scripts.h"
#include "vulkan/runtime_state.h"

namespace ef::vk {
namespace {
using Mode=FragmentMode;
bool masked(Mode mode) {return mode==Mode::Cutout || mode==Mode::MaskedGlow || mode==Mode::TranslucentShadow;}
bool lit(Mode mode) {return mode==Mode::Glow || mode==Mode::MaskedGlow;}

// The program that a material variant starts from. A pass that only writes
// depth may have received one of its own, which reads UV0 for the mask.
const GraphicsShader *pixel(const GraphicsPipeline &g,Mode mode) {
    if (masked(mode) && g.recipe->depthFragment) return g.recipe->depthFragment.get();
    return g.pixelSource.get();
}
}

std::optional<EditKey> edit_key(GraphicsPipeline &g,const Input &in,const Packet &packet,Mode mode,bool wide,bool rain) {
    if (!packet.edits || !g.recipe || !g.layout || !g.layout->extended || !g.fixed || !g.perVertex[0]) return {};
    const auto &edits=*packet.edits;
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
    if (!key.moved) return {};
    if (packet.noFade && !derived && mode!=Mode::TranslucentShadow && g.pixelSource &&
        (g.ps.outputs==3 || g.ps.outputs==31 || g.ps.cameraFade)) {
        auto &operand=g.pixelSource->fadeOperand;
        if (!operand) operand=camera_fade_operand(g.pixelSource->original);
        key.noFade=*operand!=0;
    }
    return key;
}

namespace {
VkPipeline build(GraphicsPipeline &g,const EditKey &key) {
    const auto *source=pixel(g,key.mode);
    if (!source || source->original.empty()) return {};
    std::string error;
    auto words=source->original;
    if (key.mode!=Mode::NoFade || key.noFade) {
        auto fade=source->fadeOperand;
        auto patch=variant_fragment(*source,g.layout->extras,key.mode,key.rain,key.noFade,fade,error,&g.ps,
                                    key.mode==Mode::Script?&rt->scripts.shader_rules():nullptr);
        words=std::move(patch.words);
    }
    FragmentEdits edit;
    edit.set=g.layout->extras;
    edit.offset=edit_offset(key.mode);
    edit.uv0=key.moved&1;
    edit.glow=key.moved>>4&1;
    edit.cutout=key.moved>>5&1;
    for (size_t i=0;i<key.textures.size();++i) if (key.textures[i]>=0) {
        const auto &slot=g.ps.t[key.textures[i]];
        edit.textures[i]={slot.set,slot.binding};
    }
    if (!words.empty()) words=edit_fragment(words,edit,error);
    if (words.empty()) {
        if (!error.empty() && ++rt->metrics.patchFailed<=10) rt->log<<"Draw edit: "<<error.substr(0,220)<<std::endl;
        return {};
    }
    PipelineOverrides custom;
    custom.extra=1;
    if (!(custom.ps=variant_module(words))) return {};
    if (masked(key.mode) && g.recipe->depthVertex && !(custom.vs=variant_module(g.recipe->depthVertex->original))) return {};
    return build_variant(g,g.recipe->snapshot.info,nullptr,key.wide,nullptr,false,false,&custom);
}
}

std::shared_ptr<CustomPipeline> edit_pipeline(GraphicsPipeline &g,const EditKey &key) {
    auto [it,created]=g.edits.try_emplace(key);
    if (created) {
        Timing::Measure timer{rt->metrics.variantFirstUse,&rt->metrics.currentPipelines.firstUse};
        if (const auto pipeline=build(g,key)) {
            it->second=std::make_shared<CustomPipeline>();
            it->second->device=rt->device;
            it->second->pipeline=pipeline;
        }
    }
    return it->second;
}
} // namespace ef::vk
