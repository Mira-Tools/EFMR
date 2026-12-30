#include "depth_cutout.h"
#include "pipeline_recipe.h"
#include "vulkan/runtime_state.h"
#include "shader/depth_uv.h"
#include "shader/graphics.h"
#include "shader/vertex_uv_edit.h"
#include <algorithm>

namespace ef::vk {
namespace {
std::shared_ptr<GraphicsShader> vertex(const PipelineRecipe &recipe) {
    const auto &info=recipe.snapshot.info;
    std::shared_ptr<GraphicsShader> result;
    for (u32 i=0;i<info.stageCount;++i) {
        const auto &s=info.pStages[i];
        if (s.pSpecializationInfo || std::string_view(s.pName)!="main") return {};
        if (s.stage==VK_SHADER_STAGE_VERTEX_BIT) result=recipe.sources[i];
    }
    return result;
}

bool same_inputs(const PipelineRecipe &a,const PipelineRecipe &b) {
    const auto *x=a.snapshot.info.pVertexInputState,*y=b.snapshot.info.pVertexInputState;
    if (!x || !y || x->pNext || y->pNext || !x->vertexAttributeDescriptionCount ||
        x->vertexAttributeDescriptionCount!=y->vertexAttributeDescriptionCount ||
        x->vertexBindingDescriptionCount!=y->vertexBindingDescriptionCount) return false;
    auto attributes=std::span(y->pVertexAttributeDescriptions,y->vertexAttributeDescriptionCount);
    for (const auto &v:std::span(x->pVertexAttributeDescriptions,x->vertexAttributeDescriptionCount))
        if (std::none_of(attributes.begin(),attributes.end(),[&](const auto &w){
            return v.location==w.location && v.binding==w.binding && v.format==w.format && v.offset==w.offset;
        })) return false;
    auto bindings=std::span(y->pVertexBindingDescriptions,y->vertexBindingDescriptionCount);
    for (const auto &v:std::span(x->pVertexBindingDescriptions,x->vertexBindingDescriptionCount))
        if (std::none_of(bindings.begin(),bindings.end(),[&](const auto &w){
            return v.binding==w.binding && v.stride==w.stride && v.inputRate==w.inputRate;
        })) return false;
    return true;
}
}

void remember_uv_source(const GraphicsPipeline &layout) {
    if (!layout.ps.uv0 || !layout.ps.outputs || layout.ps.t.empty() || !layout.pixelSource ||
        layout.vs.outputFormat[0]!=VK_FORMAT_R32G32_SFLOAT ||
        !graphics_varyings(layout.vs,layout.ps)) return;
    auto vs=vertex(*layout.recipe);
    if (!vs) return;
    auto &references=rt->desc.uvSources;
    references.emplace(layout.vs.fingerprint,DescriptorState::UVReference{layout.recipe,layout.pixelSource});
}

void forget_uv_source(const GraphicsPipeline &layout) {
    if (!layout.recipe || !layout.pixelSource) return;
    auto &references=rt->desc.uvSources;
    auto [it,end]=references.equal_range(layout.vs.fingerprint);
    while (it!=end) {
        auto recipe=it->second.recipe.lock();
        if (!recipe || recipe==layout.recipe) it=references.erase(it);
        else ++it;
    }
}

static bool verified_uv(const GraphicsPipeline &layout) {
    const auto &recipe=*layout.recipe;
    auto original=vertex(recipe);
    if (!original) return false;
    auto [it,end]=rt->desc.uvSources.equal_range(layout.vs.fingerprint);
    for (;it!=end;++it) {
        auto peer=it->second.pixel.lock();
        if (!peer || peer->samplesUV==false) continue;
        auto reference=it->second.recipe.lock();
        if (!reference || !same_inputs(*reference,recipe)) continue;
        auto vs=vertex(*reference);
        if (!vs || (vs!=original && vs->original!=original->original)) continue;
        // A location alone cannot establish UV semantics. Defer the graph
        // walk until a Mod actually requests a mask on a depth-only draw.
        if (!peer->samplesUV) peer->samplesUV=samples_uv0(peer->original,reflect(peer->original));
        if (*peer->samplesUV) return true;
    }
    return false;
}

// The worker can prepare a possible program from owned inputs. It cannot
// enable a cutout. That still requires the current draw's UV evidence.
DepthProgram depth_program(const PipelineRecipe &recipe,const Interface &vs,u32 extras,bool forward) {
    const auto stages=recipe.snapshot.info.stageCount;
    if (stages!=1 && stages!=2) return {};
    std::span<const u32> source;
    if (stages==2) {
        const auto pixel=recipe.snapshot.info.pStages[0].stage==VK_SHADER_STAGE_FRAGMENT_BIT?0u:1u;
        if (recipe.snapshot.info.pStages[pixel].stage!=VK_SHADER_STAGE_FRAGMENT_BIT ||
            !recipe.sources[pixel] || recipe.sources[pixel]->original.empty()) return {};
        source=recipe.sources[pixel]->original;
    }
    DepthProgram result;
    Interface extended;
    if (forward) {
        auto original=vertex(recipe);
        if (!original || vs.outputFormat[0] || vs.inputFormat[1]!=VK_FORMAT_R32G32_SFLOAT) return {};
        result.vertex=shader::expose_uv(original->original,1,0);
        if (result.vertex.empty()) return {};
        extended=reflect(result.vertex);
        auto expected=vs.outputFormat;
        expected[0]=VK_FORMAT_R32G32_SFLOAT;
        if (!extended.position || extended.inputFormat!=vs.inputFormat || extended.outputFormat!=expected) return {};
    }
    result.fragment=depth_fragment_input(forward?extended:vs,source,extras);
    return result;
}

void prepare_depth_cutout(GraphicsPipeline &layout,bool forward) {
    if (!layout.recipe || layout.recipe->depthTried || !layout.layout || !layout.layout->extended ||
        !layout.fixed || !layout.perVertex[0] || !layout.perVertex[2] || layout.ps.outputs ||
        layout.ps.inputFormat[0]) return;
    auto &recipe=*layout.recipe;
    if (!forward && (layout.vs.outputFormat[0]!=VK_FORMAT_R32G32_SFLOAT ||
        (!layout.translucentShadow && !verified_uv(layout)))) return;
    recipe.depthTried=true;
    if (recipe.snapshot.info.stageCount==2 && (!layout.pixelSource || layout.pixelSource->original.empty())) return;
    auto program=depth_program(recipe,layout.vs,layout.layout->extras,forward);
    if (program.fragment.empty()) return;
    std::shared_ptr<GraphicsShader> revised;
    if (forward) {
        revised=std::make_shared<GraphicsShader>();
        revised->device=rt->device;
        revised->original=std::move(program.vertex);
    }
    auto depth=std::make_shared<GraphicsShader>();
    depth->device=rt->device;
    depth->effects=true;
    depth->original=std::move(program.fragment);
    recipe.depthFragment=std::move(depth);
    recipe.depthVertex=std::move(revised);
    layout.masked.mode=FragmentMode::Cutout;
    layout.masked.enabled[0]=true;
}
} // namespace ef::vk
