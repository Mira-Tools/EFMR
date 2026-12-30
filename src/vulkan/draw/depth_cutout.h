#pragma once
#include <cstdint>
#include <vector>
namespace ef {struct Packet;struct Interface;}
namespace ef::vk {
struct GraphicsPipeline;
struct BatchDraw;
struct PipelineRecipe;
struct DepthProgram {
    std::vector<uint32_t> vertex,fragment;
};
DepthProgram depth_program(const PipelineRecipe &recipe,const Interface &vs,uint32_t extras,bool forward);
void remember_uv_source(const GraphicsPipeline &layout);
void forget_uv_source(const GraphicsPipeline &layout);
void prepare_depth_cutout(GraphicsPipeline &layout,bool forward=false);
void note_mask_uv(GraphicsPipeline &layout,const Packet &packet,const BatchDraw &draw);
bool has_mask_uv(const GraphicsPipeline &layout,const Packet &packet,const BatchDraw &draw);
}
