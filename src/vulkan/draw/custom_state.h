#pragma once
#include "script/scripts.h"
#include "shader/shader.h"

namespace ef::vk {
// Per-build copies. None of the overrides mutate the game snapshot.
struct CustomState {
    VkPipelineRasterizationStateCreateInfo raster{};
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    VkPipelineDepthStencilStateCreateInfo depth{};
    VkPipelineColorBlendStateCreateInfo blend{};
    VkPipelineMultisampleStateCreateInfo samples{};
    VkPipelineViewportStateCreateInfo view{};
    std::vector<VkPipelineColorBlendAttachmentState> colors;
    u32 coverage{};
    // Values that the draw has to set because the pipeline leaves them dynamic.
    std::optional<std::array<float,4>> constants;
    bool wholeTarget{};
    // The state that a failed call could not take over.
    std::string rejected;

    // features holds what the game enabled on the device. present selects
    // an overlay pass, which has no depth attachment.
    bool apply(VkGraphicsPipelineCreateInfo &info,const GraphicsPass &pass,const Interface &ps,
               const VkPhysicalDeviceFeatures &features,bool present=false);
};
// Primitives are still clipped to the viewport, as in D3D11 without a scissor.
inline constexpr VkRect2D unclipped{{0,0},{0x7fffffff,0x7fffffff}};
} // namespace ef::vk
