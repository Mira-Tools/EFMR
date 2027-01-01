#include "ttl_device.h"
#include "script/scripts.h"
#include "shader/draw_edits.h"
#include "shader/patch.h"
#include <array>
#include <cmath>
#include <cstring>

// Draws one rectangle with programs like the game's and with their edited
// versions, and reads every pixel back as floating point values.
namespace {
using namespace ttl_test;
using Words=std::vector<U>;
constexpr U size=32,texels=64;
constexpr VkFormat color=VK_FORMAT_R32G32B32A32_SFLOAT,depthFormat=VK_FORMAT_D32_SFLOAT;
constexpr U extras=1; // the set behind the game's only one

constexpr const char *vertexSource=R"(
void main(float3 p:POSITION,float2 tex:TEXCOORD0,out float4 position:SV_Position,out float2 uv:TEXCOORD0) {
    position=float4(p.xy,0.5+p.z*0.25,1);uv=tex;
})";
constexpr const char *pixelSource=R"(
Texture2D<float4> first:register(t0);
Texture2D<float4> second:register(t1);
SamplerState nearest:register(s0);
void main(float2 uv:TEXCOORD0,out float4 a:SV_Target0,out float4 b:SV_Target1) {
    a=float4(first.Sample(nearest,uv).xy,uv);
    b=float4(second.SampleLevel(nearest,uv*0.5,0).xy,0,1);
})";

struct Image {VkImage image{};VkDeviceMemory memory{};VkImageView view{};};
struct Buffer {VkBuffer buffer{};VkDeviceMemory memory{};unsigned char *data{};};
struct Draw {
    const Words *vertex{},*pixel{};
    std::array<float,4> glow{0,0,0,1};
    ef::DrawEdits edits;
};
using Pixel=std::array<float,4>;
struct Result {
    std::vector<Pixel> colors[2];
    std::vector<float> depth;
    const Pixel &at(U target,U x,U y) const {return colors[target][y*size+x];}
};

struct Test : Device {
    std::vector<Image> images;
    std::vector<Buffer> buffers;
    std::vector<VkPipeline> pipelines;
    std::vector<VkShaderModule> modules;
    VkRenderPass pass{};
    VkFramebuffer target{};
    VkDescriptorSetLayout setLayouts[2]{};
    VkPipelineLayout layout{};
    VkDescriptorPool sets{};
    VkSampler sampler{};
    Buffer vertices,output;
    VkDescriptorSet game{};

    Image image(U width,VkFormat format,VkImageUsageFlags usage,VkImageAspectFlags aspect) {
        Image out;
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType=VK_IMAGE_TYPE_2D;ci.format=format;ci.extent={width,width,1};ci.mipLevels=ci.arrayLayers=1;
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
    Buffer buffer(VkDeviceSize bytes,VkBufferUsageFlags usage,const void *data=nullptr) {
        Buffer out;
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=bytes;bi.usage=usage;
        VK(vkCreateBuffer(d,&bi,nullptr,&out.buffer));
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(d,out.buffer,&need);
        out.memory=allocate(need,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK(vkBindBufferMemory(d,out.buffer,out.memory,0));
        void *p{};
        VK(vkMapMemory(d,out.memory,0,VK_WHOLE_SIZE,0,&p));
        out.data=static_cast<unsigned char *>(p);
        if (data) std::memcpy(out.data,data,bytes);
        buffers.push_back(out);
        return out;
    }
    void begin() {
        VK(vkResetCommandPool(d,pool,0));
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK(vkBeginCommandBuffer(cmd,&info));
    }
    void submit() {
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount=1;info.pCommandBuffers=&cmd;
        VK(vkQueueSubmit(queue,1,&info,nullptr));
        VK(vkQueueWaitIdle(queue));
    }
    // Every texel holds its own coordinates, or a constant.
    Image coordinates(std::array<float,4> fixed={-1,-1,0,1}) {
        const auto out=image(texels,color,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        std::vector<Pixel> data(texels*texels);
        for (U y=0;y<texels;++y) for (U x=0;x<texels;++x)
            data[y*texels+x]={fixed[0]<0?(x+.5f)/texels:fixed[0],fixed[1]<0?(y+.5f)/texels:fixed[1],fixed[2],fixed[3]};
        const auto staging=buffer(data.size()*sizeof(Pixel),VK_BUFFER_USAGE_TRANSFER_SRC_BIT,data.data());
        begin();
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.image=out.image;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={texels,texels,1};
        vkCmdCopyBufferToImage(cmd,staging.buffer,out.image,b.newLayout,1,&copy);
        b.oldLayout=b.newLayout;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;
        b.srcAccessMask=b.dstAccessMask;b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&b);
        submit();
        return out;
    }

    void create(const ef::Interface &ps) {
        for (int i=0;i<2;++i)
            image(size,color,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        image(size,depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);
        VkAttachmentDescription attachments[3]{};
        for (auto &a:attachments) {
            a.format=color;a.samples=VK_SAMPLE_COUNT_1_BIT;
            a.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.finalLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        attachments[2].format=depthFormat;
        const VkAttachmentReference colors[]{{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
        const VkAttachmentReference depth{2,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.colorAttachmentCount=2;sub.pColorAttachments=colors;sub.pDepthStencilAttachment=&depth;
        const auto written=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        VkSubpassDependency after{0,VK_SUBPASS_EXTERNAL,VkPipelineStageFlags(written),VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT};
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount=3;rp.pAttachments=attachments;rp.subpassCount=1;rp.pSubpasses=&sub;
        rp.dependencyCount=1;rp.pDependencies=&after;
        VK(vkCreateRenderPass(d,&rp,nullptr,&pass));
        const VkImageView views[]{images[0].view,images[1].view,images[2].view};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass=pass;fb.attachmentCount=3;fb.pAttachments=views;fb.width=fb.height=size;fb.layers=1;
        VK(vkCreateFramebuffer(d,&fb,nullptr,&target));

        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for (const auto &r:ps.bindings) bindings.push_back({r.binding,r.type,1,VK_SHADER_STAGE_FRAGMENT_BIT});
        // As the runtime's own extra layout.
        const VkDescriptorSetLayoutBinding added[]{{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT},
            {1,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT},
            {2,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT}};
        for (int i=0;i<2;++i) {
            VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount=i?U(std::size(added)):U(bindings.size());li.pBindings=i?added:bindings.data();
            VK(vkCreateDescriptorSetLayout(d,&li,nullptr,&setLayouts[i]));
        }
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount=2;li.pSetLayouts=setLayouts;
        VK(vkCreatePipelineLayout(d,&li,nullptr,&layout));
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,96},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,256},
                                           {VK_DESCRIPTOR_TYPE_SAMPLER,8}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dp.maxSets=100;dp.poolSizeCount=U(std::size(sizes));dp.pPoolSizes=sizes;
        VK(vkCreateDescriptorPool(d,&dp,nullptr,&sets));
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        VK(vkCreateSampler(d,&si,nullptr,&sampler)); // nearest, repeating
        game=descriptor(0);
        const auto map=coordinates();
        for (const auto &r:ps.bindings)
            write(game,r.binding,r.type,r.type==VK_DESCRIPTOR_TYPE_SAMPLER?VK_NULL_HANDLE:map.view);

        // The rectangle leans in depth, so passes can be told apart by it.
        const float corners[][5]{{-1,-1,-1,0,0},{1,-1,0,1,0},{-1,1,0,0,1},{1,1,1,1,1}};
        vertices=buffer(sizeof(corners),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,corners);
        output=buffer(2*size*size*sizeof(Pixel)+size*size*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }
    VkDescriptorSet descriptor(U index) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool=sets;ai.descriptorSetCount=1;ai.pSetLayouts=&setLayouts[index];
        VkDescriptorSet out{};
        VK(vkAllocateDescriptorSets(d,&ai,&out));
        return out;
    }
    void write(VkDescriptorSet set,U binding,VkDescriptorType type,VkImageView view,VkBuffer uniform={},VkDeviceSize range=0) {
        const VkDescriptorImageInfo ii{sampler,view,VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorBufferInfo bi{uniform,0,range};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet=set;w.dstBinding=binding;w.descriptorCount=1;w.descriptorType=type;
        if (uniform) w.pBufferInfo=&bi;
        else w.pImageInfo=&ii;
        vkUpdateDescriptorSets(d,1,&w,0,nullptr);
    }
    VkShaderModule module(const Words &words) {
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize=words.size()*4;mi.pCode=words.data();
        VkShaderModule out{};
        VK(vkCreateShaderModule(d,&mi,nullptr,&out));
        modules.push_back(out);
        return out;
    }
    VkPipeline pipeline(const Draw &draw) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i=0;i<2;++i) {
            stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage=i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;
            stages[i].pName="main";
        }
        stages[0].module=module(*draw.vertex);
        if (draw.pixel) stages[1].module=module(*draw.pixel);
        const VkVertexInputBindingDescription stream{0,20,VK_VERTEX_INPUT_RATE_VERTEX};
        const VkVertexInputAttributeDescription attributes[]{{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{1,0,VK_FORMAT_R32G32_SFLOAT,12}};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vi.vertexBindingDescriptionCount=1;vi.pVertexBindingDescriptions=&stream;
        vi.vertexAttributeDescriptionCount=2;vi.pVertexAttributeDescriptions=attributes;
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        const VkViewport viewport{0,0,float(size),float(size),0,1};
        const VkRect2D scissor{{0,0},{size,size}};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount=vp.scissorCount=1;vp.pViewports=&viewport;vp.pScissors=&scissor;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.depthTestEnable=ds.depthWriteEnable=VK_TRUE;ds.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;
        // Colour adds up, so a pixel that two layers draw is visible.
        VkPipelineColorBlendAttachmentState blend[2]{};
        for (auto &b:blend) {
            b.blendEnable=VK_TRUE;b.colorWriteMask=draw.pixel?15:0;
            b.srcColorBlendFactor=b.dstColorBlendFactor=b.srcAlphaBlendFactor=b.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount=2;cb.pAttachments=blend;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount=draw.pixel?2:1;info.pStages=stages;info.pVertexInputState=&vi;info.pInputAssemblyState=&ia;
        info.pViewportState=&vp;info.pRasterizationState=&rs;info.pMultisampleState=&ms;info.pDepthStencilState=&ds;
        info.pColorBlendState=&cb;info.layout=layout;info.renderPass=pass;
        VkPipeline result{};
        VK(vkCreateGraphicsPipelines(d,nullptr,1,&info,nullptr,&result));
        pipelines.push_back(result);
        return result;
    }
    Result render(std::initializer_list<Draw> draws,VkImageView glowMap={},VkImageView coverage={}) {
        struct Ready {VkPipeline pipeline;VkDescriptorSet set;};
        std::vector<Ready> ready;
        for (const auto &draw:draws) {
            struct {std::array<float,4> glow;decltype(draw.edits.rows) rows;} values{draw.glow,draw.edits.rows};
            const auto uniform=buffer(sizeof(values),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,&values);
            const auto set=descriptor(1);
            write(set,0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,{},uniform.buffer,sizeof(values));
            if (glowMap) write(set,1,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,glowMap);
            if (coverage) write(set,2,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,coverage);
            ready.push_back({pipeline(draw),set});
        }
        begin();
        VkClearValue clear[3]{};
        clear[2].depthStencil.depth=1;
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass=pass;rp.framebuffer=target;rp.renderArea.extent={size,size};rp.clearValueCount=3;rp.pClearValues=clear;
        vkCmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
        const VkDeviceSize zero=0;
        vkCmdBindVertexBuffers(cmd,0,1,&vertices.buffer,&zero);
        for (const auto &r:ready) {
            const VkDescriptorSet both[]{game,r.set};
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,r.pipeline);
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,2,both,0,nullptr);
            vkCmdDraw(cmd,4,1,0,0);
        }
        vkCmdEndRenderPass(cmd);
        constexpr VkDeviceSize bytes=size*size*sizeof(Pixel);
        for (U i=0;i<3;++i) {
            VkBufferImageCopy copy{};
            copy.bufferOffset=i*bytes;copy.imageExtent={size,size,1};
            copy.imageSubresource={VkImageAspectFlags(i<2?VK_IMAGE_ASPECT_COLOR_BIT:VK_IMAGE_ASPECT_DEPTH_BIT),0,0,1};
            vkCmdCopyImageToBuffer(cmd,images[i].image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,output.buffer,1,&copy);
        }
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        submit();
        Result out;
        for (U i=0;i<2;++i) {
            out.colors[i].resize(size*size);
            std::memcpy(out.colors[i].data(),output.data+i*bytes,bytes);
        }
        out.depth.resize(size*size);
        std::memcpy(out.depth.data(),output.data+2*bytes,size*size*4);
        return out;
    }

    ~Test() {
        if (!d) return;
        vkDeviceWaitIdle(d);
        for (auto p:pipelines) vkDestroyPipeline(d,p,nullptr);
        for (auto m:modules) vkDestroyShaderModule(d,m,nullptr);
        for (auto &b:buffers) {vkDestroyBuffer(d,b.buffer,nullptr);vkFreeMemory(d,b.memory,nullptr);}
        vkDestroySampler(d,sampler,nullptr);
        vkDestroyDescriptorPool(d,sets,nullptr);
        vkDestroyPipelineLayout(d,layout,nullptr);
        for (auto l:setLayouts) vkDestroyDescriptorSetLayout(d,l,nullptr);
        vkDestroyFramebuffer(d,target,nullptr);
        vkDestroyRenderPass(d,pass,nullptr);
        for (auto &i:images) {vkDestroyImageView(d,i.view,nullptr);vkDestroyImage(d,i.image,nullptr);vkFreeMemory(d,i.memory,nullptr);}
    }
};

Words compile(const char *source,VkShaderStageFlagBits stage) {
    std::string error;
    auto words=ef::compile_hlsl(source,stage,error);
    if (words.empty()) std::cerr<<error<<'\n';
    CHECK(!words.empty());
    return words;
}
Words edited(const Words &words,ef::FragmentEdits edit) {
    edit.set=extras;edit.offset=16;
    std::string error;
    auto out=ef::edit_fragment(words,edit,error);
    if (out.empty()) std::cerr<<error<<'\n';
    CHECK(!out.empty());
    return out;
}
// Both hold a coordinate. A texel is as exact as the texture is fine.
bool same(float texel,float coordinate) {
    const float part=coordinate-std::floor(coordinate),off=std::abs(texel-part);
    return std::min(off,1-off)<=.5f/texels+1e-4f;
}
std::array<float,2> uv_at(U x,U y) {return {(x+.5f)/size,(y+.5f)/size};}

void coordinates(Test &test,const Words &vertex,const Words &pixel,const ef::Interface &io) {
    ef::DrawEdits values;
    values.rows[0]={2,.5f,.25f,-.125f};
    values.rows[2]={3,-1,0,.5f};
    values.rows[4]={1,2,.5f,0};
    values.rows[5]={1,1,.5f,0};
    const auto apply=[&](unsigned row,std::array<float,2> uv) {
        const auto &r=values.rows[row];
        return std::array<float,2>{uv[0]*r[0]+r[2],uv[1]*r[1]+r[3]};
    };
    const auto check=[&](const Result &r,bool all,bool second) {
        for (U y=0;y<size;++y) for (U x=0;x<size;++x) {
            const auto uv=all?apply(0,uv_at(x,y)):uv_at(x,y);
            const auto &a=r.at(0,x,y),&b=r.at(1,x,y);
            CHECK(same(a[0],uv[0]) && same(a[1],uv[1]));
            CHECK(std::abs(a[2]-uv[0])<1e-5f && std::abs(a[3]-uv[1])<1e-5f);
            std::array<float,2> half{uv[0]*.5f,uv[1]*.5f};
            if (second) half=apply(2,half);
            CHECK(same(b[0],half[0]) && same(b[1],half[1]));
        }
    };
    check(test.render({{&vertex,&pixel}}),false,false);
    ef::FragmentEdits all,one;
    all.uv0=true;
    one.textures[1]={io.t[1].set,io.t[1].binding};
    const auto moved=edited(pixel,all),single=edited(pixel,one);
    check(test.render({{&vertex,&moved,{0,0,0,1},values}}),true,false);
    check(test.render({{&vertex,&single,{0,0,0,1},values}}),false,true);
    one.uv0=true;
    const auto both=edited(pixel,one);
    check(test.render({{&vertex,&both,{0,0,0,1},values}}),true,true);

    // An emission map on its own coordinates, with a mask on others.
    const auto light=test.coordinates();
    const auto mask=test.image(texels,color,VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    test.begin();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.image=mask.image;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    b.newLayout=VK_IMAGE_LAYOUT_GENERAL;b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(test.cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
    // Opaque on the left half of the map only.
    std::vector<Pixel> halves(texels*texels);
    for (U i=0;i<halves.size();++i) halves[i]={0,0,0,i%texels<texels/2?1.f:0.f};
    const auto staging=test.buffer(halves.size()*sizeof(Pixel),VK_BUFFER_USAGE_TRANSFER_SRC_BIT,halves.data());
    VkBufferImageCopy copy{};
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};copy.imageExtent={texels,texels,1};
    vkCmdCopyBufferToImage(test.cmd,staging.buffer,mask.image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
    b.oldLayout=b.newLayout;b.srcAccessMask=b.dstAccessMask;b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(test.cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&b);
    test.submit();
    std::string error;
    const auto variant=ef::material_fragment(pixel,extras,ef::FragmentMode::MaskedGlow,error);
    CHECK(!variant.words.empty());
    ef::FragmentEdits maps;
    maps.glow=maps.cutout=true;
    const auto lit=edited(variant.words,maps);
    const auto r=test.render({{&vertex,&lit,{0,0,0,1},values}},light.view,mask.view);
    for (U y=0;y<size;++y) for (U x=0;x<size;++x) {
        const auto uv=uv_at(x,y),glow=apply(4,uv);
        const bool kept=x>=size/2; // the mask moved by half of its width
        CHECK(kept==(r.depth[y*size+x]<1));
        const auto &a=r.at(0,x,y);
        if (!kept) {CHECK(!a[0] && !a[1]);continue;}
        // The colour of a texel survives the hue rotation only roughly.
        CHECK(std::min(std::abs(a[0]-(glow[0]-std::floor(glow[0]))),1-std::abs(a[0]-(glow[0]-std::floor(glow[0]))))<.02f);
        CHECK(std::min(std::abs(a[1]-(glow[1]-std::floor(glow[1]))),1-std::abs(a[1]-(glow[1]-std::floor(glow[1]))))<.02f);
        CHECK(same(r.at(1,x,y)[0],uv[0]*.5f));
    }
}

// Two layers on the two sides of one front, in a colour pass and in a pass
// of depth alone. Every pixel belongs to exactly one of them.
void dissolves(Test &test,const Words &vertex,const Words &pixel) {
    std::string error;
    ef::FragmentEdits cut;
    cut.dissolve=true;cut.location=11;
    const auto moved=ef::expose_position(vertex,0,cut.location,error);
    CHECK(!moved.empty());
    const auto color=edited(pixel,cut),depth=edited(ef::empty_fragment(),cut);
    cut.edge=true;
    const auto lit=edited(pixel,cut);
    // The rectangle spans -1 to 1, and its depth runs across it.
    const float n[]{.36f,.48f,.8f},width=.3f;
    const auto along=[&](U x,U y) {
        const auto uv=uv_at(x,y);
        const float px=uv[0]*2-1,py=uv[1]*2-1;
        // Depth is -1, 0, 0 and 1 at the corners, in two flat triangles.
        return px*n[0]+py*n[1]+(uv[0]+uv[1]-1)*n[2];
    };
    for (const float front:{-3.f,-.4f,0.f,.55f,3.f}) {
        ef::DrawEdits ahead,behind;
        ahead.rows[ef::DrawEdits::Plane]={n[0],n[1],n[2],front};
        behind.rows[ef::DrawEdits::Plane]={-n[0],-n[1],-n[2],-front};
        ahead.rows[ef::DrawEdits::Edge]=behind.rows[ef::DrawEdits::Edge]={4,2,1,width};
        const Draw far{&moved,&color,{0,0,0,1},ahead},close{&moved,&color,{0,0,0,1},behind};
        const auto one=test.render({far}),other=test.render({close}),both=test.render({far,close});
        const auto shadow=test.render({{&moved,&depth,{0,0,0,1},ahead}});
        const auto glow=test.render({{&moved,&lit,{0,0,0,1},ahead}});
        U kept=0;
        for (U y=0;y<size;++y) for (U x=0;x<size;++x) {
            const auto i=y*size+x;
            const float d=along(x,y)-front;
            const bool a=one.at(1,x,y)[3]==1,b=other.at(1,x,y)[3]==1;
            if (std::abs(d)>1e-4f) CHECK(a==(d>0) && b==(d<0));
            // No hole along the front, and no pixel that both of them draw
            // unless the front runs through its very centre.
            CHECK(a || b);
            CHECK(both.at(1,x,y)[3]==float(a)+float(b) && (!(a && b) || std::abs(d)<1e-4f));
            // Depth goes with the colour, in a pass without a program too.
            CHECK((one.depth[i]<1)==a && one.depth[i]==shadow.depth[i] && both.depth[i]<1);
            kept+=a;
            if (!a) {CHECK(glow.at(0,x,y)==Pixel({0,0,0,0}) && glow.at(1,x,y)==Pixel({0,0,0,0}));continue;}
            const float k=std::max(0.f,1-d/width),light=k*k;
            for (int c=0;c<3;++c)
                CHECK(std::abs(glow.at(0,x,y)[c]-one.at(0,x,y)[c]-light*ahead.rows[ef::DrawEdits::Edge][c])<2e-3f);
            CHECK(glow.at(0,x,y)[3]==one.at(0,x,y)[3] && glow.at(1,x,y)==one.at(1,x,y));
        }
        CHECK(front<-2?kept==size*size:front>2?kept==0:kept>0 && kept<size*size);
    }
}
}

int main() {
    Diagnostics diagnostics;
    try {
        const auto vertex=compile(vertexSource,VK_SHADER_STAGE_VERTEX_BIT),pixel=compile(pixelSource,VK_SHADER_STAGE_FRAGMENT_BIT);
        const auto io=ef::reflect(pixel);
        Test test;
        test.open(diagnostics);
        test.create(io);
        coordinates(test,vertex,pixel,io);
        dissolves(test,vertex,pixel);
    } catch (const std::exception &e) {
        std::cerr<<"Failed: "<<e.what()<<'\n';
        return 1;
    }
    std::cout<<"Draw edits validation="<<diagnostics.errors<<"/"<<diagnostics.warnings<<'\n';
    return diagnostics.errors || diagnostics.warnings;
}
