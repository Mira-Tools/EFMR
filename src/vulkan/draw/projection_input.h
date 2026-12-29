#pragma once
#include "pipeline_recipe.h"
#include "script/scripts.h"

namespace ef::vk {
// Bind only private copies to the private queue. These views are valid
// under the recording lock until copy() completes, never across submission.
struct ProjectionInput {
    struct Slice {
        View owner;
        VkDeviceSize offset,range;
        std::span<const unsigned char> bytes;
    };
    std::vector<Slice> slices;
    VkDeviceSize size{};
    std::vector<VkVertexInputAttributeDescription> attributes;
    std::vector<VkVertexInputBindingDescription> bindings;
    std::array<VkDeviceSize,16> offsets{};
    std::array<u32,16> strides{};
    bool wide{};
    std::vector<Register> registers;
    std::vector<VkDescriptorBufferInfo> buffers;
    u32 vertexStage{};
    bool prepare(const CommandState &,const GraphicsPipeline &,const Input &,const DrawSlots &,const Draw &);
    void copy(unsigned char *dst) const;
};
}
