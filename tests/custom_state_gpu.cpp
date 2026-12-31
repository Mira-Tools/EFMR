#include "ttl_device.h"
#include "vulkan/draw/custom_state.h"
#include "shader/shader.h"
#include <array>
#include <cstring>

// Two draws into two colour targets and a stencil buffer, with every state
// taken from script lines. The first marks the left half of the stencil
// buffer. The second draws only there and blends each target differently.
namespace {
using namespace ttl_test;
constexpr U size=8;
constexpr VkFormat color=VK_FORMAT_R8G8B8A8_UNORM;
constexpr const char *source=R"(
struct Pixel {float4 first:SV_Target0;float4 second:SV_Target1;};
void vertex_main(uint id:SV_VertexID,out float4 position:SV_Position) {
    float2 uv=float2(id&1,(id>>1)&1);
    position=float4(id<4?uv.x*2-1:uv.x-1,1-uv.y*2,0,1);
}
Pixel pixel_main() {Pixel p;p.first=p.second=float4(0.25,0.5,0.25,0.25);return p;}
)";

struct Image {VkImage image{};VkDeviceMemory memory{};VkImageView view{};};

struct Test : Device {
    std::vector<Image> images;
    std::vector<VkPipeline> pipelines;
    std::array<VkShaderModule,2> modules{};
    VkRenderPass pass{};
    VkFramebuffer target{};
    VkPipelineLayout layout{};
    VkBuffer output{};
    VkDeviceMemory outputMemory{};
    VkFormat stencil{};

    Image image(VkFormat format,VkImageUsageFlags usage,VkImageAspectFlags aspect) {
        Image out;
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType=VK_IMAGE_TYPE_2D;ci.format=format;ci.extent={size,size,1};ci.mipLevels=ci.arrayLayers=1;
        ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.usage=usage;
        VK(vkCreateImage(d,&ci,nullptr,&out.image));
        VkMemoryRequirements need{};
        vkGetImageMemoryRequirements(d,out.image,&need);
        out.memory=allocate(need,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        VK(vkBindImageMemory(d,out.image,out.memory,0));
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image=out.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=format;vi.subresourceRange={aspect,0,1,0,1};
        VK(vkCreateImageView(d,&vi,nullptr,&out.view));
        images.push_back(out);
        return out;
    }

    void create() {
        for (auto format:{VK_FORMAT_D24_UNORM_S8_UINT,VK_FORMAT_D32_SFLOAT_S8_UINT}) {
            VkFormatProperties known{};
            vkGetPhysicalDeviceFormatProperties(gpu,format,&known);
            if (!stencil && (known.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) stencil=format;
        }
        CHECK(stencil);
        for (int i=0;i<2;++i)
            image(color,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        image(stencil,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT);
        VkAttachmentDescription attachments[3]{};
        for (auto &a:attachments) {
            a.format=color;a.samples=VK_SAMPLE_COUNT_1_BIT;
            a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        attachments[2].format=stencil;attachments[2].storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[2].stencilLoadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[2].finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkAttachmentReference colors[]{{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
        const VkAttachmentReference depth{2,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.colorAttachmentCount=2;sub.pColorAttachments=colors;sub.pDepthStencilAttachment=&depth;
        VkSubpassDependency after{0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT};
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount=3;rp.pAttachments=attachments;rp.subpassCount=1;rp.pSubpasses=&sub;
        rp.dependencyCount=1;rp.pDependencies=&after;
        VK(vkCreateRenderPass(d,&rp,nullptr,&pass));
        const VkImageView views[]{images[0].view,images[1].view,images[2].view};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass=pass;fb.attachmentCount=3;fb.pAttachments=views;fb.width=fb.height=size;fb.layers=1;
        VK(vkCreateFramebuffer(d,&fb,nullptr,&target));
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        VK(vkCreatePipelineLayout(d,&li,nullptr,&layout));
        for (int i=0;i<2;++i) {
            std::string text=source,error;
            text.replace(text.find(i?"pixel_main":"vertex_main"),i?10:11,"main");
            const auto words=ef::compile_hlsl(text,i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT,error);
            if (words.empty()) std::cerr<<error<<'\n';
            CHECK(!words.empty());
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            mi.codeSize=words.size()*4;mi.pCode=words.data();
            VK(vkCreateShaderModule(d,&mi,nullptr,&modules[i]));
        }
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=2*size*size*4;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VK(vkCreateBuffer(d,&bi,nullptr,&output));
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(d,output,&need);
        outputMemory=allocate(need,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK(vkBindBufferMemory(d,output,outputMemory,0));
    }

    VkPipeline pipeline(std::vector<std::pair<std::string,std::string>> states,const VkPhysicalDeviceFeatures &features) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i=0;i<2;++i) {
            stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage=i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;
            stages[i].module=modules[i];stages[i].pName="main";
        }
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        const VkViewport viewport{0,0,float(size),float(size),0,1};
        const VkRect2D scissor{{0,0},{1,1}};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount=vp.scissorCount=1;vp.pViewports=&viewport;vp.pScissors=&scissor;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthCompareOp=VK_COMPARE_OP_ALWAYS;
        VkPipelineColorBlendAttachmentState blend[2]{};
        blend[0].colorWriteMask=blend[1].colorWriteMask=15;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount=2;cb.pAttachments=blend;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount=2;info.pStages=stages;info.pVertexInputState=&vi;info.pInputAssemblyState=&ia;info.pViewportState=&vp;
        info.pRasterizationState=&rs;info.pMultisampleState=&ms;info.pDepthStencilState=&ds;info.pColorBlendState=&cb;
        info.layout=layout;info.renderPass=pass;
        ef::GraphicsPass lines;
        lines.states=std::move(states);
        ef::vk::CustomState state;
        CHECK(state.apply(info,lines,{},features));
        VkPipeline result{};
        VK(vkCreateGraphicsPipelines(d,nullptr,1,&info,nullptr,&result));
        pipelines.push_back(result);
        return result;
    }

    void run(const VkPhysicalDeviceFeatures &features) {
        create();
        const auto mark=pipeline({{"scissor_enable","false"},{"mask","0"},{"stencil_enable","true"},{"stencil_ref","5"},
            {"stencil_write_mask","0x4"},{"stencil_front","always replace keep keep"},{"stencil_back","always replace keep keep"}},features);
        const auto draw=pipeline({{"scissor_enable","false"},{"blend[1]","add one one"},{"blend","add blend_factor zero"},
            {"blend_factor[0]","0.5"},{"blend_factor[1]","1"},{"alpha","add zero one"},{"stencil_enable","true"},{"stencil_ref","6"},
            {"stencil_read_mask","4"},{"stencil_front","equal keep keep keep"},{"stencil_back","equal keep keep keep"}},features);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK(vkBeginCommandBuffer(cmd,&begin));
        VkClearValue clear[3]{};
        for (int i=0;i<2;++i) clear[i].color={{.25f,.25f,.25f,1}};
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass=pass;rp.framebuffer=target;rp.renderArea.extent={size,size};rp.clearValueCount=3;rp.pClearValues=clear;
        vkCmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,mark);
        vkCmdDraw(cmd,4,1,4,0);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,draw);
        vkCmdDraw(cmd,4,1,0,0);
        vkCmdEndRenderPass(cmd);
        for (U i=0;i<2;++i) {
            VkBufferImageCopy copy{};
            copy.bufferOffset=i*size*size*4;copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={size,size,1};
            vkCmdCopyImageToBuffer(cmd,images[i].image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,output,1,&copy);
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;
        VK(vkQueueSubmit(queue,1,&submit,nullptr));
        VK(vkQueueWaitIdle(queue));
        void *mapped{};
        VK(vkMapMemory(d,outputMemory,0,VK_WHOLE_SIZE,0,&mapped));
        const auto *pixels=static_cast<const unsigned char *>(mapped);
        const auto at=[&](U image,U x,U y) {return pixels+(image*size*size+y*size+x)*4;};
        const auto is=[](const unsigned char *p,std::array<float,4> want) {
            for (int i=0;i<4;++i) if (std::abs(p[i]-want[i]*255)>1.5f) return false;
            return true;
        };
        for (U y=0;y<size;++y) for (U x=0;x<size;++x) {
            const bool inside=x<size/2;
            CHECK(is(at(0,x,y),inside?std::array{.125f,.5f,0.f,1.f}:std::array{.25f,.25f,.25f,1.f}));
            CHECK(is(at(1,x,y),inside?std::array{.5f,.75f,.5f,1.f}:std::array{.25f,.25f,.25f,1.f}));
        }
        vkUnmapMemory(d,outputMemory);
    }

    ~Test() {
        if (!d) return;
        vkDeviceWaitIdle(d);
        for (auto p:pipelines) vkDestroyPipeline(d,p,nullptr);
        for (auto m:modules) vkDestroyShaderModule(d,m,nullptr);
        vkDestroyBuffer(d,output,nullptr);vkFreeMemory(d,outputMemory,nullptr);
        vkDestroyPipelineLayout(d,layout,nullptr);
        vkDestroyFramebuffer(d,target,nullptr);
        vkDestroyRenderPass(d,pass,nullptr);
        for (auto &i:images) {vkDestroyImageView(d,i.view,nullptr);vkDestroyImage(d,i.image,nullptr);vkFreeMemory(d,i.memory,nullptr);}
    }
};
}

int main() {
    Diagnostics diagnostics;
    try {
        VkPhysicalDeviceFeatures features{};
        features.independentBlend=VK_TRUE;
        Test test;
        test.open(diagnostics,&features);
        test.run(features);
    } catch (const std::exception &e) {
        std::cerr<<"Failed: "<<e.what()<<'\n';
        return 1;
    }
    std::cout<<"Two targets and stencil validation="<<diagnostics.errors<<"/"<<diagnostics.warnings<<'\n';
    return diagnostics.errors || diagnostics.warnings;
}
