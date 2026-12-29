#include "projection_pipeline.h"
#include "variant_build.h"
#include "vulkan/runtime_state.h"
#include "shader/module_hash.h"
#include <spirv/unified1/spirv.h>
#include <algorithm>

namespace ef::vk {
namespace {
// Reproduce only an ordinary vertex program with one entry point. The
// geometry stage owns a separate push constant range. A game program
// expecting external push constants, additional views or draw IDs needs
// evidence that this private path does not have.
bool plain_vertex(std::span<const u32> words) {
    unsigned entries=0;
    for (size_t i=5;i<words.size();) {
        const auto n=words[i]>>16,op=words[i]&65535;
        if (!n || n>words.size()-i) return false;
        if (op==SpvOpEntryPoint && (n<4 || words[i+1]!=SpvExecutionModelVertex || ++entries>1)) return false;
        if (op==SpvOpCapability && (n!=2 || words[i+1]!=SpvCapabilityShader)) return false;
        if (op==SpvOpVariable && (n<4 || words[i+3]==SpvStorageClassPushConstant)) return false;
        i+=n;
    }
    return entries==1;
}
}

ProjectionPipeline::~ProjectionPipeline() {
    if (pipeline) api.DestroyPipeline(device,pipeline,nullptr);
    if (pool) api.DestroyDescriptorPool(device,pool,nullptr);
    if (layout) api.DestroyPipelineLayout(device,layout,nullptr);
    for (auto l:layouts) if (l) api.DestroyDescriptorSetLayout(device,l,nullptr);
}

bool ProjectionPipeline::create(const GraphicsPipeline &source,const ProjectionInput &input,VkRenderPass pass,
                                VkShaderModule geometry,VkShaderModule pixel) {
    device=rt->device;
    recipe=source.recipe;
    strides=input.strides;
    wide=input.wide;
    const auto &vs=source.recipe->sources[input.vertexStage]->original;
    if (!plain_vertex(vs) || module_hash(vs)!=source.vs.moduleHash) return false;
    std::array<std::vector<VkDescriptorSetLayoutBinding>,8> bySet;
    u32 count=0;
    for (const auto &r:input.registers) {
        bySet[r.set].push_back({r.binding,r.type,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr});
        count=std::max(count,r.set+1);
    }
    layouts.resize(count);
    sets.resize(count);
    for (u32 i=0;i<count;++i) {
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount=u32(bySet[i].size());ci.pBindings=bySet[i].data();
        if (api.CreateDescriptorSetLayout(device,&ci,nullptr,&layouts[i])!=VK_SUCCESS) return false;
    }
    VkPushConstantRange dimensions{VK_SHADER_STAGE_GEOMETRY_BIT,0,3*sizeof(u32)};
    VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    li.setLayoutCount=count;li.pSetLayouts=layouts.data();
    li.pushConstantRangeCount=1;li.pPushConstantRanges=&dimensions;
    if (api.CreatePipelineLayout(device,&li,nullptr,&layout)!=VK_SUCCESS) return false;
    const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,u32(source.vs.cb.size())},
                                       {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.poolSizeCount=2;pi.pPoolSizes=sizes;pi.maxSets=count;
    if (api.CreateDescriptorPool(device,&pi,nullptr,&pool)!=VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool=pool;ai.descriptorSetCount=count;ai.pSetLayouts=layouts.data();
    if (api.AllocateDescriptorSets(device,&ai,sets.data())!=VK_SUCCESS) return false;

    // Only the vertex stage, its original entry point, specialization
    // constants and actual vertex formats carry over from the game.
    VkPipelineShaderStageCreateInfo stages[3]{source.recipe->snapshot.info.pStages[input.vertexStage],
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_GEOMETRY_BIT,geometry,"main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,pixel,"main"}};
    VkPipelineVertexInputStateCreateInfo v{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    v.vertexBindingDescriptionCount=u32(input.bindings.size());v.pVertexBindingDescriptions=input.bindings.data();
    v.vertexAttributeDescriptionCount=u32(input.attributes.size());v.pVertexAttributeDescriptions=input.attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology=VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount=viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth=1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState color{};
    color.colorWriteMask=15;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount=1;blend.pAttachments=&color;
    const VkDynamicState states[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount=2;dyn.pDynamicStates=states;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount=3;info.pStages=stages;info.layout=layout;info.renderPass=pass;
    info.pVertexInputState=&v;info.pInputAssemblyState=&assembly;info.pViewportState=&viewport;
    info.pRasterizationState=&raster;info.pMultisampleState=&samples;
    info.pColorBlendState=&blend;info.pDynamicState=&dyn;
    stages[0].module=variant_module(vs);
    if (!stages[0].module) return false;
    const auto result=api.CreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&info,nullptr,&pipeline);
    api.DestroyShaderModule(device,stages[0].module,nullptr);
    return result==VK_SUCCESS && pipeline;
}

void ProjectionPipeline::bind(VkCommandBuffer cmd,VkBuffer buffer,ProjectionInput &input) {
    std::array<VkWriteDescriptorSet,5> writes{};
    for (size_t i=0;i<input.registers.size();++i) {
        const auto &r=input.registers[i];
        auto &write=writes[i];
        input.buffers[i].buffer=buffer;
        write.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet=sets[r.set];write.dstBinding=r.binding;
        write.descriptorCount=1;write.descriptorType=r.type;
        write.pBufferInfo=&input.buffers[i];
    }
    api.UpdateDescriptorSets(device,u32(input.registers.size()),writes.data(),0,nullptr);
    api.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    api.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,u32(sets.size()),sets.data(),0,nullptr);
    for (const auto &b:input.bindings) api.CmdBindVertexBuffers(cmd,b.binding,1,&buffer,&input.offsets[b.binding]);
}
} // namespace ef::vk
