#pragma once
#include "projection_input.h"

namespace ef::vk {
// Layout and descriptor storage belong only to this copy of the VS.
// No descriptor set or pipeline layout owned by the game is submitted.
struct ProjectionPipeline {
    VkDevice device{};
    VkPipeline pipeline{};
    VkPipelineLayout layout{};
    VkDescriptorPool pool{};
    std::vector<VkDescriptorSetLayout> layouts;
    std::vector<VkDescriptorSet> sets;
    std::weak_ptr<PipelineRecipe> recipe;
    std::array<u32,16> strides{};
    bool wide{};
    ~ProjectionPipeline();
    bool create(const GraphicsPipeline &source,const ProjectionInput &input,VkRenderPass pass,
                VkShaderModule geometry,VkShaderModule pixel);
    void bind(VkCommandBuffer cmd,VkBuffer buffer,ProjectionInput &input);
};
}
