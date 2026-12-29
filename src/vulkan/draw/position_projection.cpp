#include "position_projection.h"
#include "projection_pipeline.h"
#include "variant_build.h"
#include "vulkan/frame/overlay_targets.h"
#include "vulkan/runtime_state.h"
#include <algorithm>
#include <bit>

namespace ef::vk {
namespace {
// The private viewport has a positive height, so pixel zero is at -1
// instead of +1. The original VS result itself is never transformed.
constexpr auto geometryText=R"(
    [[vk::push_constant]] cbuffer Layout {uint width; uint height; uint start;};
    struct Source {float4 clip:SV_Position;};
    struct Sample {
        float4 position:SV_Position;
        nointerpolation float4 clip:TEXCOORD0;
    #if POINT_SIZE
        [[vk::builtin("PointSize")]] float size:PSIZE;
    #endif
    };
    [maxvertexcount(1)]
    void main(point Source input[1],uint primitive:SV_PrimitiveID,inout PointStream<Sample> output) {
        uint at=primitive+start;
        if (at>=width*height) return;
        float2 pixel=float2(at%width,at/width)+0.5;
        Sample result;
        result.position=float4(pixel/float2(width,height)*2-1,0,1);
        result.clip=input[0].clip;
    #if POINT_SIZE
        result.size=1;
    #endif
        output.Append(result);
    }
)";
constexpr auto pixelText=R"(
    float4 main(nointerpolation float4 clip:TEXCOORD0):SV_Target0 {return clip;}
)";

struct Staging {
    VkDevice device{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    unsigned char *mapped{};
    VkDeviceSize capacity{};
    ~Staging() {
        if (mapped) api.UnmapMemory(device,memory);
        if (buffer) api.DestroyBuffer(device,buffer,nullptr);
        if (memory) api.FreeMemory(device,memory,nullptr);
    }
    bool create(VkDeviceSize bytes) {
        device=rt->device;capacity=std::bit_ceil(bytes);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=capacity;
        bi.usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        if (api.CreateBuffer(device,&bi,nullptr,&buffer)!=VK_SUCCESS) return false;
        VkMemoryRequirements requirements{};
        api.GetBufferMemoryRequirements(device,buffer,&requirements);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize=requirements.size;
        constexpr auto flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (u32 i=0;i<rt->memory.memoryTypeCount;++i) {
            if (!(requirements.memoryTypeBits&(1u<<i)) || (rt->memory.memoryTypes[i].propertyFlags&flags)!=flags) continue;
            ai.memoryTypeIndex=i;
            if (api.AllocateMemory(device,&ai,nullptr,&memory)!=VK_SUCCESS) continue;
            if (api.BindBufferMemory(device,buffer,memory,0)!=VK_SUCCESS) return false;
            void *ptr{};
            if (api.MapMemory(device,memory,0,capacity,0,&ptr)!=VK_SUCCESS) return false;
            mapped=static_cast<unsigned char *>(ptr);
            return true;
        }
        return false;
    }
};
}

class ProjectionRenderer {
    VkDevice device{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkShaderModule geometry{},pixel{};
    PFN_vkCmdCopyImage copyImage{};
    PFN_vkCmdPushConstants push{};
    std::unique_ptr<Staging> staging;
    std::vector<std::unique_ptr<ProjectionPipeline>> programs;
    std::vector<std::shared_ptr<OverlayLayer>> layers;
    bool blocked{},submitted{};
    unsigned notices{};

    bool initialize() {
        if (blocked) return false;
        if (cmd) return true;
        blocked=true;
        device=rt->device;
        if (!api.device) return false;
        copyImage=reinterpret_cast<PFN_vkCmdCopyImage>(api.device(device,"vkCmdCopyImage"));
        push=reinterpret_cast<PFN_vkCmdPushConstants>(api.device(device,"vkCmdPushConstants"));
        if (!copyImage || !push) return false;
        std::string error;
        const std::string define=rt->geometryPointSize?"#define POINT_SIZE 1\n":"#define POINT_SIZE 0\n";
        auto gs=compile_hlsl(define+geometryText,VK_SHADER_STAGE_GEOMETRY_BIT,error);
        auto ps=compile_hlsl(pixelText,VK_SHADER_STAGE_FRAGMENT_BIT,error);
        if (gs.empty() || ps.empty()) return false;
        geometry=variant_module(gs);pixel=variant_module(ps);
        if (!geometry || !pixel) return false;
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.queueFamilyIndex=rt->privateFamily;
        if (api.CreateCommandPool(device,&ci,nullptr,&pool)!=VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool=pool;ai.commandBufferCount=1;
        if (api.AllocateCommandBuffers(device,&ai,&cmd)!=VK_SUCCESS) return false;
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (api.CreateFence(device,&fi,nullptr,&fence)!=VK_SUCCESS) return false;
        blocked=false;
        return true;
    }

    OverlayLayer *acquire(const View &target) {
        const auto &old=target.data->texture;
        // A shader cannot turn an ordinary game image into this renderer's
        // private atlas. Only a verified previous generation may be copied.
        if (old && (old->width!=target.data->width || old->height!=target.data->height ||
            std::none_of(layers.begin(),layers.end(),[&](const auto &l){return &l->color==old.get();}))) return nullptr;
        for (const auto &layer:layers) {
            const auto &c=layer->color;
            if (layer.use_count()==1 && c.width==target.data->width && c.height==target.data->height)
                return layer.get();
        }
        uint64_t available=64ull<<20;
        for (const auto &l:layers) available-=l->color.allocation;
        auto layer=std::make_shared<OverlayLayer>();
        View view=target;
        view.viewFormat=2;
        if (!layer->create(view,available,true)) return nullptr;
        return layers.emplace_back(std::move(layer)).get();
    }

    ProjectionPipeline *program(const GraphicsPipeline &source,const ProjectionInput &input,VkRenderPass pass) {
        for (const auto &variant:programs)
            if (variant->recipe.lock()==source.recipe && variant->strides==input.strides && variant->wide==input.wide)
                return variant->pipeline?variant.get():nullptr;
        auto variant=std::make_unique<ProjectionPipeline>();
        const bool ok=variant->create(source,input,pass,geometry,pixel);
        if (programs.size()>=16) programs.erase(programs.begin());
        auto &stored=programs.emplace_back(std::move(variant));
        return ok?stored.get():nullptr;
    }

    void barrier(VkImage image,VkImageLayout before,VkImageLayout after,VkAccessFlags from,VkAccessFlags to) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        b.oldLayout=before;b.newLayout=after;b.image=image;b.srcAccessMask=from;b.dstAccessMask=to;
        api.CmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0,0,nullptr,0,nullptr,1,&b);
    }

    bool record(OverlayLayer &layer,ProjectionPipeline &pipeline,ProjectionInput &input,
                const Draw &draw,const Texture *old,u32 offset) {
        const auto &color=layer.color;
        const u32 w=color.width,h=color.height;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (api.BeginCommandBuffer(cmd,&begin)!=VK_SUCCESS) return false;
        if (old) {
            // Several calls may fill disjoint submeshes or actor slots.
            // Never mutate a view still referenced by a previous dispatch.
            barrier(old->image,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
            barrier(color.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                0,VK_ACCESS_TRANSFER_WRITE_BIT);
            VkImageCopy region{};
            region.srcSubresource=region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            region.extent={w,h,1};
            copyImage(cmd,old->image,VK_IMAGE_LAYOUT_GENERAL,color.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
            barrier(color.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        }
        VkClearValue clear{};
        VkRenderPassBeginInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rp.renderPass=old?layer.load:layer.clear;
        rp.framebuffer=layer.framebuffer;rp.renderArea.extent={w,h};
        rp.clearValueCount=1;rp.pClearValues=&clear;
        api.CmdBeginRenderPass(cmd,&rp,VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport{0,0,float(w),float(h),0,1};
        api.CmdSetViewport(cmd,0,1,&viewport);
        api.CmdSetScissor(cmd,0,1,&rp.renderArea);
        pipeline.bind(cmd,staging->buffer,input);
        const u32 range[]{w,h,offset};
        push(cmd,pipeline.layout,VK_SHADER_STAGE_GEOMETRY_BIT,0,sizeof(range),range);
        api.CmdDraw(cmd,draw.count,1,draw.first,0);
        api.CmdEndRenderPass(cmd);
        barrier(color.image,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        return api.EndCommandBuffer(cmd)==VK_SUCCESS;
    }

public:
    ~ProjectionRenderer() {
        if (submitted) api.WaitForFences(device,1,&fence,VK_TRUE,UINT64_MAX);
        if (pool) api.DestroyCommandPool(device,pool,nullptr);
        if (fence) api.DestroyFence(device,fence,nullptr);
        if (geometry) api.DestroyShaderModule(device,geometry,nullptr);
        if (pixel) api.DestroyShaderModule(device,pixel,nullptr);
    }
    bool execute(const CommandState &state,const GraphicsPipeline &source,const Input &in,const DrawSlots &slots,
                 const Draw &draw,const View &target,u32 offset) {
        const auto reject=[&](const char *reason) {
            if (notices++<8) rt->log<<"Position projection kept original: "<<reason<<std::endl;
            return false;
        };
        if (!rt->geometryShader || !rt->privateQueue || rt->queues.contains(rt->privateQueue) ||
            rt->privateFamily>=rt->families.size() ||
            !(rt->families[rt->privateFamily].queueFlags&VK_QUEUE_GRAPHICS_BIT) ||
            !(rt->families[rt->privateFamily].queueFlags&VK_QUEUE_COMPUTE_BIT)) return reject("device or queue");
        if (!target.data || !target.data->image || !target.data->privateColor || target.original>=0 ||
            target.offset || target.length || (target.viewFormat && target.viewFormat!=2) ||
            !target.data->file.empty() || target.data->imageViewSerial || target.data->gamePixels ||
            target.data->bytes || target.data->mapped || target.data->mips!=1 || target.data->layers!=1 ||
            target.data->format!="r32g32b32a32_float" || target.data->width>4096 || target.data->height>4096 ||
            uint64_t(offset)+draw.count>uint64_t(target.data->width)*target.data->height) return reject("target");
        ProjectionInput input;
        if (!input.prepare(state,source,in,slots,draw)) return reject("vertex inputs or pass");
        if (!initialize()) return reject("initialization");
        if (api.ResetCommandPool(device,pool,0)!=VK_SUCCESS) return reject("command pool");
        auto *layer=acquire(target);
        if (!layer) return reject("image allocation or ownership");
        auto *variant=program(source,input,layer->clear);
        if (!variant) return reject("vertex program");
        if (!staging || staging->capacity<input.size) {
            auto next=std::make_unique<Staging>();
            if (!next->create(input.size)) return reject("snapshot allocation");
            staging=std::move(next);
        }
        input.copy(staging->mapped);
        if (!record(*layer,*variant,input,draw,target.data->texture.get(),offset) ||
            api.ResetFences(device,1,&fence)!=VK_SUCCESS) return reject("recording");
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;
        if (api.QueueSubmit(rt->privateQueue,1,&submit,fence)!=VK_SUCCESS) {
            blocked=true;
            return reject("submission");
        }
        submitted=true;
        {
            Timing::Measure wait{rt->metrics.privateWait};
            if (api.WaitForFences(device,1,&fence,VK_TRUE,UINT64_MAX)!=VK_SUCCESS) {
                blocked=true;
                return reject("private fence");
            }
        }
        submitted=false;
        const auto owner=std::find_if(layers.begin(),layers.end(),[&](const auto &l){return l.get()==layer;});
        target.data->before_write();
        target.data->texture=std::shared_ptr<Texture>(*owner,&layer->color);
        ++rt->metrics.privateDraws;
        return true;
    }
};

ProjectionCall::~ProjectionCall() {
    for (auto &entry:undo) *entry.target=std::move(entry.previous);
}

bool ProjectionCall::project(const Input &input,const DrawSlots &slots,const Draw &draw,const View &target,u32 offset) noexcept {
    try {
        if (target.data && std::none_of(undo.begin(),undo.end(),[&](const auto &e){return e.target==target.data;}))
            undo.push_back({target.data,*target.data});
        if (!rt->projection) rt->projection=std::make_shared<ProjectionRenderer>();
        if (rt->projection->execute(state,pipeline,input,slots,draw,target,offset)) return true;
    } catch (...) { /* Failed staging must not suppress the original draw. */ }
    ++rt->metrics.privateMisses;
    return false;
}
} // namespace ef::vk
