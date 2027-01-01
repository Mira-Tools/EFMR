#include "vulkan/runtime_state.h"
#include "vulkan/draw/edit_variants.h"
#include "vulkan/draw/packet.h"
#include "vulkan/draw/pipeline_recipe.h"
#include "shader/draw_edits.h"
#include "shader/patch.h"
#include <spirv/unified1/spirv.h>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>

using namespace ef;
using namespace ef::vk;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
template<class T> T handle(uintptr_t n) {return reinterpret_cast<T>(n);}
u32 count(std::span<const u32> words,u32 op) {
    u32 sum=0;
    for (size_t i=5;i<words.size();i+=words[i]>>16) sum+=(words[i]&65535)==op;
    return sum;
}
std::vector<u32> pixel(const std::string &source) {
    std::string error;
    auto words=compile_hlsl(source,VK_SHADER_STAGE_FRAGMENT_BIT,error);
    if (words.empty()) std::cerr<<error<<'\n';
    return words;
}
constexpr auto textures=R"(
Texture2D<float4> first:register(t0);
Texture2D<float4> second:register(t1);
SamplerState linear0:register(s0);
)";

int programs() {
    // Direct reads, a derived coordinate and explicit derivatives.
    const auto game=pixel(std::string(textures)+R"(
void main(float2 uv:TEXCOORD0,float3 normal:TEXCOORD1,out float4 a:SV_Target0,out float4 b:SV_Target1) {
    a=first.Sample(linear0,uv*3+normal.xy)+second.SampleGrad(linear0,uv,ddx(uv),ddy(uv));
    b=second.SampleLevel(linear0,uv,0)*uv.x;
})");
    CHECK(!game.empty());
    const auto before=game;
    const auto io=reflect(game);
    CHECK(io.t.size()==2);
    std::string error;
    FragmentEdits all;
    all.set=3;all.offset=16;all.uv0=true;
    const auto moved=edit_fragment(game,all,error);
    CHECK(!moved.empty() && game==before);
    const auto after=reflect(moved);
    CHECK(after.inputFormat==io.inputFormat && after.outputFormat==io.outputFormat && after.outputs==io.outputs);
    // One more uniform block, no texture, and the same number of samples.
    CHECK(after.bindings.size()==io.bindings.size()+1 && after.cb.back().set==3 && !after.cb.back().binding);
    for (const u32 op:{SpvOpImageSampleImplicitLod,SpvOpImageSampleExplicitLod,SpvOpKill}) CHECK(count(moved,op)==count(game,op));
    // A single texture leaves the reads of the varying alone.
    FragmentEdits one;
    one.set=3;one.offset=16;
    one.textures[1]={io.t[1].set,io.t[1].binding};
    const auto single=edit_fragment(game,one,error);
    CHECK(!single.empty() && single!=moved);
    // Both taps of the second texture, and the two derivatives of the first tap.
    CHECK(count(single,SpvOpFAdd)==count(game,SpvOpFAdd)+2 && count(single,SpvOpFMul)==count(game,SpvOpFMul)+4);
    one.textures[1]={7,7};
    CHECK(edit_fragment(game,one,error).empty());

    // A wider varying keeps its other half. A single component is a read too.
    const auto wide=pixel(std::string(textures)+R"(
float4 main(float4 uv:TEXCOORD0):SV_Target0 {return first.Sample(linear0,uv.xy)+uv.z+uv.y;})");
    CHECK(!edit_fragment(wide,all,error).empty());
    // Nothing to move without UV0, and a program that is no fragment.
    const auto none=pixel("float4 main(float3 n:TEXCOORD1):SV_Target0 {return n.xyzz;}");
    CHECK(edit_fragment(none,all,error).empty() && edit_fragment({},all,error).empty());
    auto broken=game;
    broken[0]=0;
    CHECK(edit_fragment(broken,all,error).empty());

    // On top of a material variant the maps follow UV0, or move alone.
    const auto masked=material_fragment(game,3,FragmentMode::MaskedGlow,error);
    CHECK(!masked.words.empty());
    FragmentEdits maps;
    maps.set=3;maps.offset=16;maps.glow=maps.cutout=true;
    const auto both=edit_fragment(masked.words,maps,error);
    CHECK(!both.empty() && count(both,SpvOpImageFetch)==2 && count(both,SpvOpKill)==1);
    maps.uv0=true;
    CHECK(!edit_fragment(masked.words,maps,error).empty());
    // A dissolve asks for the position and may end the program. Light needs
    // a colour to add to.
    FragmentEdits sweep;
    sweep.set=3;sweep.offset=16;sweep.dissolve=true;sweep.location=9;
    const auto cut=edit_fragment(game,sweep,error);
    CHECK(!cut.empty() && count(cut,SpvOpKill)==1 && count(cut,SpvOpFunction)==count(game,SpvOpFunction)+1);
    CHECK(reflect(cut).inputFormat[9]==VK_FORMAT_R32G32B32_SFLOAT);
    sweep.edge=true;
    const auto lit=edit_fragment(game,sweep,error);
    CHECK(!lit.empty() && count(lit,SpvOpFunction)==count(game,SpvOpFunction)+2);
    sweep.uv0=true;
    CHECK(!edit_fragment(masked.words,sweep,error).empty());
    sweep.uv0=false;
    const auto depth=pixel("void main(float4 p:SV_Position) {if (p.x<1) discard;}");
    CHECK(edit_fragment(depth,sweep,error).empty());
    sweep.edge=false;
    CHECK(!edit_fragment(depth,sweep,error).empty() && !edit_fragment(empty_fragment(),sweep,error).empty());
    // What is written before the program runs cannot be cut by it.
    const auto early=pixel("[earlydepthstencil] float4 main(float2 uv:TEXCOORD0):SV_Target0 {return uv.xyxy;}");
    CHECK(edit_fragment(early,sweep,error).empty() && !edit_fragment(early,all,error).empty());
    const auto vertex=compile_hlsl("float4 main(float3 p:POSITION,float4 q:TEXCOORD5,out float2 uv:TEXCOORD0):SV_Position {uv=p.xy;return float4(p,1)+q;}",
                                   VK_SHADER_STAGE_VERTEX_BIT,error);
    for (const u32 input:{0u,1u}) {
        const auto out=expose_position(vertex,input,9,error);
        CHECK(!out.empty() && reflect(out).outputFormat[9]==VK_FORMAT_R32G32B32_SFLOAT && reflect(out).inputFormat==reflect(vertex).inputFormat);
    }
    CHECK(expose_position(vertex,2,9,error).empty() && expose_position(vertex,0,0,error).empty() && expose_position(game,0,9,error).empty());
    CHECK(error.empty());
    return 0;
}

u32 pipelines{},modules{},alive{};
int keys() {
    auto runtime=std::make_unique<Runtime>();
    rt=runtime.get();
    api.CreateShaderModule=[](VkDevice,const VkShaderModuleCreateInfo *,const VkAllocationCallbacks *,VkShaderModule *out) {
        *out=handle<VkShaderModule>(++modules);
        return VK_SUCCESS;
    };
    api.DestroyShaderModule=[](VkDevice,VkShaderModule,const VkAllocationCallbacks *){};
    api.CreateGraphicsPipelines=[](VkDevice,VkPipelineCache,u32,const VkGraphicsPipelineCreateInfo *info,
                                  const VkAllocationCallbacks *,VkPipeline *out) {
        // Only the layout with the extra set can hold the values.
        if (info->layout!=handle<VkPipelineLayout>(2)) return VK_ERROR_UNKNOWN;
        *out=handle<VkPipeline>(++pipelines);
        ++alive;
        return VK_SUCCESS;
    };
    api.DestroyPipeline=[](VkDevice,VkPipeline,const VkAllocationCallbacks *){--alive;};
    api.DestroyPipelineLayout=[](VkDevice,VkPipelineLayout,const VkAllocationCallbacks *){};
    std::array<VkPipelineShaderStageCreateInfo,2> stages{};
    for (auto &s:stages) s.pName="main";
    stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;
    stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;
    auto make=[&](const std::string &source) {
        auto g=std::make_unique<GraphicsPipeline>();
        std::string error;
        auto vs=std::make_shared<GraphicsShader>(),ps=std::make_shared<GraphicsShader>();
        vs->original=compile_hlsl("float4 main(float3 p:POSITION,out float2 uv:TEXCOORD0):SV_Position {uv=p.xy;return float4(p,1);}",
                                  VK_SHADER_STAGE_VERTEX_BIT,error);
        ps->original=pixel(source);
        g->vs=reflect(vs->original);g->ps=reflect(ps->original);
        g->perVertex[0]=g->perVertex[2]=true;
        g->layout=std::make_shared<PipelineLayout>();
        g->layout->extended=handle<VkPipelineLayout>(2);g->layout->extras=3;
        g->recipe=std::make_shared<PipelineRecipe>();
        g->recipe->sources={vs,ps};
        g->recipe->snapshot.info.stageCount=2;
        g->recipe->snapshot.info.pStages=stages.data();
        g->pixelSource=ps;
        return g;
    };
    auto g=make(std::string(textures)+R"(
void main(float2 uv:TEXCOORD0,out float4 a:SV_Target0,out float4 b:SV_Target1) {
    a=first.Sample(linear0,uv);b=second.Sample(linear0,uv);})");
    Input in;
    in.materials={0,1,-1};
    auto edits=std::make_shared<DrawEdits>();
    const auto key=[&](unsigned moved,FragmentMode mode=FragmentMode::NoFade) {
        edits->moved=uint8_t(moved);
        return edit_key(*g,in,*edits,mode,false,false,false);
    };
    // A role that this pass has no texture for does not cost a pipeline.
    CHECK(!key(0) && !key(1<<3) && !key(1<<4) && !key(1<<5));
    const auto all=key(1),both=key(1|1<<1),unbound=key(1|1<<3);
    CHECK(all && both && *all!=*both && *unbound==*all);
    CHECK(both->textures[0]==0 && both->textures[1]==-1);
    const auto first=edit_pipeline(*g,*all).get();
    CHECK(first && pipelines==1);
    // Values are not part of the key: an animation never builds again.
    edits->rows[0]={2,2,.25f,0};
    CHECK(edit_pipeline(*g,*key(1)).get()==first && pipelines==1);
    CHECK(edit_pipeline(*g,*both).get()!=first && pipelines==2);
    // Another slot for the same role is another program.
    in.materials={1,0,-1};
    CHECK(edit_pipeline(*g,*key(1|1<<1)) && pipelines==3);
    const auto glow=key(1|1<<4,FragmentMode::Glow);
    CHECK(glow && (glow->moved&1<<4) && edit_pipeline(*g,*glow) && pipelines==4);
    // The release that the game's own pipeline triggers covers them all.
    CHECK(alive==4);
    // A reload of other rules drops ShaderRegex combinations only. What a
    // recording still holds stays.
    const auto recorded=g->edits[EditKey{FragmentMode::Script}].pipeline=std::make_shared<CustomPipeline>();
    recorded->pipeline=handle<VkPipeline>(99);
    ++alive;
    g->clear_script(nullptr);
    CHECK(alive==5 && g->edits.size()==4);
    g->release_variants(nullptr);
    CHECK(alive==1);
    // Nothing in this pass reads a coordinate.
    g=make("void main(float3 n:TEXCOORD1,out float4 a:SV_Target0) {a=n.xyzz;}");
    in.materials={-1,-1,-1};
    CHECK(!key(1));
    rt=nullptr;
    return 0;
}

struct Built {std::vector<u32> vertex,pixel;u32 stages{};DWORD thread{};};
std::mutex builds;
std::map<uintptr_t,std::vector<u32>> code;
std::vector<Built> built;

// One mesh in five kinds of pass. Whatever the pass is for, the same plane
// has to cut it, or the cut shows as a hole or as a shadow of nothing.
int passes() {
    auto runtime=std::make_unique<Runtime>();
    rt=runtime.get();
    const auto cmd=handle<VkCommandBuffer>(1);
    rt->fxLayout=handle<VkDescriptorSetLayout>(3);
    api.CreateShaderModule=[](VkDevice,const VkShaderModuleCreateInfo *ci,const VkAllocationCallbacks *,VkShaderModule *out) {
        std::lock_guard lock(builds);
        const auto id=uintptr_t(100+code.size());
        code[id].assign(ci->pCode,ci->pCode+ci->codeSize/4);
        *out=handle<VkShaderModule>(id);
        return VK_SUCCESS;
    };
    api.CreateGraphicsPipelines=[](VkDevice,VkPipelineCache,u32,const VkGraphicsPipelineCreateInfo *info,
                                  const VkAllocationCallbacks *,VkPipeline *out) {
        std::lock_guard lock(builds);
        auto &b=built.emplace_back();
        b.stages=info->stageCount;
        b.thread=GetCurrentThreadId();
        for (u32 i=0;i<info->stageCount;++i)
            (info->pStages[i].stage==VK_SHADER_STAGE_VERTEX_BIT?b.vertex:b.pixel)=code[reinterpret_cast<uintptr_t>(info->pStages[i].module)];
        *out=handle<VkPipeline>(1000+built.size());
        return VK_SUCCESS;
    };
    api.DestroyPipeline=[](VkDevice,VkPipeline,const VkAllocationCallbacks *){};
    api.DestroyDescriptorPool=[](VkDevice,VkDescriptorPool,const VkAllocationCallbacks *){};
    api.CreateDescriptorPool=[](VkDevice,const VkDescriptorPoolCreateInfo *,const VkAllocationCallbacks *,VkDescriptorPool *out) {
        *out=handle<VkDescriptorPool>(5);
        return VK_SUCCESS;
    };
    api.AllocateDescriptorSets=[](VkDevice,const VkDescriptorSetAllocateInfo *,VkDescriptorSet *out) {
        static uintptr_t next=500;
        *out=handle<VkDescriptorSet>(++next);
        return VK_SUCCESS;
    };
    static VkDescriptorBufferInfo values;
    api.UpdateDescriptorSets=[](VkDevice,u32 n,const VkWriteDescriptorSet *w,u32,const VkCopyDescriptorSet *) {
        for (u32 i=0;i<n;++i) if (w[i].pBufferInfo) values=*w[i].pBufferInfo;
    };
    std::vector<unsigned char> memory(1<<16);
    auto &page=rt->recordings[cmd].pages.emplace_back();
    page.buffer=handle<VkBuffer>(7);page.ptr=memory.data();page.capacity=memory.size();

    std::string error;
    auto vertex=std::make_shared<GraphicsShader>();
    vertex->original=compile_hlsl("float4 main(float3 p:POSITION,float2 t:TEXCOORD0,out float2 uv:TEXCOORD0):SV_Position {uv=t;return float4(p,1);}",
                                  VK_SHADER_STAGE_VERTEX_BIT,error);
    auto bare=std::make_shared<GraphicsShader>();
    bare->original=compile_hlsl("float4 main(float3 p:POSITION,float2 t:TEXCOORD0):SV_Position {return float4(p,t.x);}",
                                VK_SHADER_STAGE_VERTEX_BIT,error);
    std::array<VkPipelineShaderStageCreateInfo,2> stages{};
    for (auto &s:stages) s.pName="main";
    stages[0].stage=VK_SHADER_STAGE_VERTEX_BIT;
    stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;
    VkVertexInputAttributeDescription attributes[]={{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{1,1,VK_FORMAT_R32G32_SFLOAT,0}};
    VkPipelineVertexInputStateCreateInfo streams{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    streams.vertexAttributeDescriptionCount=2;streams.pVertexAttributeDescriptions=attributes;
    const auto make=[&](const std::shared_ptr<GraphicsShader> &vs,const char *source) {
        auto g=std::make_unique<GraphicsPipeline>();
        std::shared_ptr<GraphicsShader> ps;
        if (source) {
            ps=std::make_shared<GraphicsShader>();
            ps->original=pixel(source);
            g->ps=reflect(ps->original);
        }
        g->vs=reflect(vs->original);
        g->perVertex[0]=true;g->stride[0]=12;
        g->layout=std::make_shared<PipelineLayout>();
        g->layout->extended=handle<VkPipelineLayout>(2);g->layout->extras=2;
        g->recipe=std::make_shared<PipelineRecipe>();
        g->recipe->sources={vs,ps};
        auto &info=g->recipe->snapshot.info;
        info.stageCount=ps?2:1;info.pStages=stages.data();info.pVertexInputState=&streams;
        g->pixelSource=ps;
        return g;
    };
    struct Pass {const char *name;std::unique_ptr<GraphicsPipeline> g;u32 outputs;};
    std::vector<Pass> list;
    list.push_back({"lit",make(vertex,"void main(float2 uv:TEXCOORD0,out float4 a:SV_Target0,out float4 b:SV_Target1) {a=b=uv.xyxy;}"),3});
    list.push_back({"shading",make(vertex,R"(void main(float2 uv:TEXCOORD0,out float4 a:SV_Target0,out float4 b:SV_Target1,
        out float4 c:SV_Target2,out float4 d:SV_Target3,out float4 e:SV_Target4) {a=b=c=d=e=uv.xyxy;})"),31});
    list.push_back({"outline",make(vertex,"float4 main(float2 uv:TEXCOORD0):SV_Target0 {return uv.xyxy;}"),1});
    list.push_back({"depth",make(vertex,"void main(float2 uv:TEXCOORD0) {if (uv.x<0.5) discard;}"),0});
    list.push_back({"shadow",make(bare,nullptr),0});

    CommandState state;
    state.vb[0].buffer=handle<VkBuffer>(9);
    const auto edits=[](float side,bool leaving) {
        auto e=std::make_shared<DrawEdits>();
        e->dissolve=e->edge=true;
        e->leaving=leaving;
        e->rows[DrawEdits::Plane]={0,0,side,side*.5f};
        e->rows[DrawEdits::Edge]={4,2,1,.1f};
        return e;
    };
    for (auto &pass:list) {
        Input in{0x11223344,3};
        in.outputs=pass.outputs;in.depth=true;
        std::array<Packet,2> layers{Packet{DrawSlots(Slots{}),{3,0,0},1,0},Packet{DrawSlots(Slots{}),{3,0,0},1,0}};
        layers[0].edits=edits(1,true);
        layers[1].edits=edits(-1,false);
        std::array<BatchDraw,2> batch;
        built.clear();
        for (int i=0;i<2;++i) {
            CHECK(prepare_packets(cmd,state,*pass.g,in,std::span(layers).subspan(i,1),std::span(batch).subspan(i,1))==1);
            CHECK(batch[i].dissolved && batch[i].pipeline && batch[i].extra && batch[i].draw.count==3);
            // The values of this layer, where the program reads them.
            CHECK(values.range==16+sizeof(DrawEdits::rows));
            CHECK(!memcmp(memory.data()+values.offset+16,layers[i].edits->rows.data(),sizeof(DrawEdits::rows)));
        }
        // Both layers share one program: a front that moves builds nothing.
        CHECK(batch[0].pipeline==batch[1].pipeline && batch[0].extra!=batch[1].extra && built.size()==1);
        const auto &b=built.front();
        const auto vs=reflect(b.vertex),ps=reflect(b.pixel);
        CHECK(b.stages==2 && ps.outputs==pass.outputs);
        // The rest position goes through a varying that both stages agree on.
        u32 shared=0;
        for (u32 i=0;i<16;++i) if (ps.inputFormat[i]==VK_FORMAT_R32G32B32_SFLOAT && vs.outputFormat[i]==ps.inputFormat[i]) ++shared;
        CHECK(shared==1);
        const auto original=pass.g->pixelSource?count(pass.g->pixelSource->original,SpvOpKill):0;
        CHECK(count(b.pixel,SpvOpKill)==original+1);
        // Only the lit pass shows the light of the front.
        const auto functions=pass.g->pixelSource?count(pass.g->pixelSource->original,SpvOpFunction):1;
        CHECK(count(b.pixel,SpvOpFunction)==functions+(pass.outputs==3?2:1));
    }
    CHECK(rt->metrics.dissolved==10 && !rt->metrics.unavailableDissolves);

    // A pass that cannot be cut: the old parts are left out of it, the new
    // ones show at once. Neither can stay behind.
    attributes[0].binding=3;
    auto blind=make(vertex,"void main(float2 uv:TEXCOORD0,out float4 a:SV_Target0,out float4 b:SV_Target1) {a=b=uv.xyxy;}");
    Input in{0x11223344,3};
    in.outputs=3;
    for (const bool leaving:{true,false}) {
        Packet layer{DrawSlots(Slots{}),{3,0,0},1,0};
        layer.edits=edits(1,leaving);
        BatchDraw draw;
        CHECK(prepare_packets(cmd,state,*blind,in,{&layer,1},{&draw,1})==1);
        CHECK(!draw.dissolved && !draw.pipeline && draw.draw.count==(leaving?0u:3u));
    }
    CHECK(rt->metrics.unavailableDissolves==2);
    attributes[0].binding=0;

    // Before anything changes, the worker builds what a change will need.
    // The draw itself stays as it is.
    auto ahead=make(vertex,"void main(float2 uv:TEXCOORD0,out float4 a:SV_Target0,out float4 b:SV_Target1) {a=b=uv.xyxy;}");
    built.clear();
    Packet still{DrawSlots(Slots{}),{3,0,0},1,0};
    still.upcoming=edits(1,false);
    const auto look=[&] {
        BatchDraw draw;
        if (prepare_packets(cmd,state,*ahead,in,{&still,1},{&draw,1})!=1 || draw.pipeline || draw.extra) return false;
        return true;
    };
    CHECK(look() && ahead->edits.size()==1 && ahead->edits.begin()->second.warm);
    for (int i=0;i<500 && !ahead->edits.begin()->second.settled;++i) {
        Sleep(2);
        CHECK(look());
    }
    CHECK(ahead->edits.begin()->second.pipeline && built.size()==1 && built.front().thread!=GetCurrentThreadId());
    still.edits=still.upcoming;
    BatchDraw draw;
    CHECK(prepare_packets(cmd,state,*ahead,in,{&still,1},{&draw,1})==1 && draw.dissolved && built.size()==1);
    CHECK(draw.pipeline==ahead->edits.begin()->second.pipeline->pipeline);
    rt->variantWarmer.reset();
    rt->recordings.clear();
    rt=nullptr;
    return 0;
}

int scripts() {
    namespace fs=std::filesystem;
    const auto mods=fs::absolute("draw-edits-case/Mods"),dir=mods/"Local";
    fs::remove_all(mods);
    fs::create_directories(dir);
    Scripts vm;
    auto load=[&](std::string_view data,std::string_view features="uv-transform") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures"<<(features.empty()?"":",")<<features<<"\nentry=look.ini\n";
        std::ofstream(dir/"look.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    constexpr auto head="[TextureOverrideA]\nhash=11223344\nmatch_index_count=6\nhandling=skip\n";
    auto draw=[&] {
        Input in{0x11223344,6};
        in.outputs=3;in.pixelViews=8;in.materials={0,1,2};
        return vm.execute(in);
    };
    load(std::string(head)+"material.uv=1,1,0,0\ndrawindexed=3,0,0\n","");
    CHECK(vm.stats().fallbackPacks==1);
    for (const auto bad:{"material.uv=1,1,0","material.uv=1,1,0,0,0","material.uv=","material.uv=1,,0,0","material.wetness.uv=1,1,0,0"}) {
        load(std::string(head)+bad+"\ndrawindexed=3,0,0\n");
        CHECK(vm.stats().fallbackPacks==1);
    }
    load(std::string(R"([Constants]
global $sheet=5
)")+head+R"(
drawindexed=3,0,0
material.uv=0.25,0.5,$sheet%4*0.25,$sheet//4*0.5
drawindexed=3,0,0
material=save
material.glow.uv=2,2,0,time
drawindexed=3,0,0
material=restore
drawindexed=3,0,0
material.uv=1,1,0,0
drawindexed=3,0,0
material.diffuse.uv=1,1,0.5,0
material=clear
drawindexed=3,0,0
)","uv-transform,material-state");
    CHECK(!vm.stats().fallbackPacks && vm.stats().features.uvTransform);
    vm.present({.time=3});
    auto out=draw();
    CHECK(!out.failed && out.draws.size()==6);
    const auto &d=out.draws;
    CHECK(!d[0].edits && d[1].edits && d[1].edits->moved==1);
    CHECK(d[1].edits->rows[0]==std::array<float,4>({.25f,.5f,.25f,.5f}));
    CHECK(d[2].edits->moved==(1|1<<4) && d[2].edits->rows[4]==std::array<float,4>({2,2,0,3}) && d[2].edits->rows[0]==d[1].edits->rows[0]);
    CHECK(*d[3].edits==*d[1].edits);
    // The identity asks for nothing, and a draw never keeps the last one's.
    CHECK(!d[4].edits && !d[5].edits);
    CHECK(!draw().draws[0].edits);
    // Without a draw of its own, the caller's draw takes the edit.
    load("[TextureOverrideA]\nhash=11223344\nmatch_index_count=6\nmaterial.diffuse.uv=1,1,0.5,0\n");
    out=draw();
    CHECK(out.skip && out.draws.size()==1 && out.draws[0].edits && out.draws[0].edits->moved==2);
    // A value that is no number leaves the game's draw alone.
    load(std::string(head)+"material.uv=1,1,0,1/0\ndrawindexed=3,0,0\n");
    out=draw();
    CHECK(out.failed && out.draws.empty() && !out.skip);

    // Scripts outside of a package can use it as well, next to ps-t slots.
    fs::remove_all(dir);
    fs::create_directories(dir);
    std::ofstream(dir/"plain.ini")<<head<<"material.uv=1,1,0.5,0\ndrawindexed=3,0,0\nmaterial.uv=null\ndrawindexed=3,0,0\n";
    vm.load(mods);
    CHECK(vm.stats().features.uvTransform && !vm.stats().invalid);
    out=draw();
    CHECK(!out.failed && out.draws.size()==2 && out.draws[0].edits && !out.draws[1].edits && !out.draws[0].namedMaterial);
    return 0;
}
}

int main() {
    for (const auto test:{programs,keys,passes,scripts}) if (const auto line=test()) return line;
    std::cout<<"Draw edits: programs, keys, passes and scripts\n";
    return 0;
}
