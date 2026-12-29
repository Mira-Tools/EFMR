#include "ttl_device.h"
#include "script/setup.h"
#include "shader/module_hash.h"
#include "vulkan/draw/position_projection.h"
#include "vulkan/draw/pipeline_recipe.h"
#include "vulkan/draw/variants.h"
#include "vulkan/runtime_state.h"
#include <cstring>
#include <fstream>

using namespace ef;
namespace fs=std::filesystem;
namespace {
using Pixel=std::array<float,4>;
using Pixels=std::array<Pixel,32>;
const fs::path root="projection-case/Mods";

// This vertex program supplies its own projection. Deliberately include
// negative values, a nonconstant W and offscreen positions. A substitute
// matrix or a pixel-stage reconstruction cannot reproduce these values.
constexpr auto source=R"(
    cbuffer Frame:register(b0) {float4 scale;};
    cbuffer Actor:register(b1) {float4 offset;};
    cbuffer Config:register(b2) {float4 instances[4096];};
    StructuredBuffer<float4> palette:register(t0);
    float4 main(float4 p:POSITION,uint vertex:SV_VertexID,uint instance:SV_InstanceID):SV_Position {
        return p*scale+offset+instances[instance]+palette[vertex];
    }
)";
constexpr auto consumer=R"(
    Texture2D<float4> projected : register(t0);
    RWStructuredBuffer<float4> values : register(u0);
    [numthreads(32,1,1)] void main(uint i:SV_DispatchThreadID) {
        values[i]=projected.Load(int3(i%8,i/8,0));
    }
)";

View buffer(u32 count) {
    View v{std::make_shared<Data>()};
    v.data->bytes=std::make_shared<Bytes>(count*16);
    v.data->stride=16;
    return v;
}
void set(View &v,u32 index,Pixel value) {std::memcpy(v.write().data()+index*16,value.data(),16);}
Pixel expected(u32 i) {return {float(i)*2+2,-float(i)*3-1,6,float(i)+3};}
struct Registry {
    std::unique_ptr<vk::Runtime> runtime=std::make_unique<vk::Runtime>();
    vk::Loader previous=vk::api;
    Registry(ttl_test::Device &d,bool pointSize) {
        vk::rt=runtime.get();
        runtime->device=d.d;runtime->physical=d.gpu;runtime->memory=d.memory;
        runtime->privateQueue=d.queue;runtime->privateFamily=d.family;
        runtime->geometryShader=true;runtime->geometryPointSize=pointSize;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(d.gpu,&props);
        runtime->maxSets=props.limits.maxBoundDescriptorSets;
        runtime->uniformRefAlignment=props.limits.minUniformBufferOffsetAlignment;
        runtime->storageRefAlignment=props.limits.minStorageBufferOffsetAlignment;
        u32 count=0;
        vkGetPhysicalDeviceQueueFamilyProperties(d.gpu,&count,nullptr);
        runtime->families.resize(count);
        vkGetPhysicalDeviceQueueFamilyProperties(d.gpu,&count,runtime->families.data());
        runtime->log.open("projection-case/test.log",std::ios::app);
        vk::api.device=vkGetDeviceProcAddr;
#define INSTALL(name) vk::api.name=vk##name;
        EF_VULKAN_API(INSTALL)
#undef INSTALL
        runtime->kernels.start(d.d,d.memory,{d.family,0},vkGetDeviceProcAddr,std::cerr);
    }
    ~Registry() {
        runtime.reset();
        vk::rt=nullptr;vk::api=previous;
    }
};

struct Game {
    vk::CommandState state;
    vk::GraphicsPipeline pipeline;
    VkPipelineShaderStageCreateInfo stages[2]{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,VK_NULL_HANDLE,"main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,VK_NULL_HANDLE,"main"}};
    VkVertexInputBindingDescription binding{0,16,VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attribute{0,0,VK_FORMAT_R32G32B32A32_SFLOAT,0};
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,nullptr,0,1,&binding,1,&attribute};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,nullptr,0,VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    Input input{0x12345678,3};
    Slots slots;
    View frame=buffer(1),actor=buffer(1),poses=buffer(16),palette=buffer(9);
    View target{std::make_shared<Data>()};
    vk::Upload original;
    Game() {
        std::string error;
        auto program=std::make_shared<vk::GraphicsShader>();
        program->original=compile_hlsl(source,VK_SHADER_STAGE_VERTEX_BIT,error);
        CHECK(!program->original.empty());
        program->replayable=true;
        pipeline.vs=reflect(program->original);
        pipeline.vs.moduleHash=module_hash(program->original);
        CHECK(pipeline.vs.cb.size()==3 && pipeline.vs.cb[2].indexed && pipeline.vs.t.size()==1);
        pipeline.recipe=std::make_shared<vk::PipelineRecipe>();
        auto &info=pipeline.recipe->snapshot.info;
        info.stageCount=2;info.pStages=stages;info.pVertexInputState=&vertex;info.pInputAssemblyState=&assembly;
        pipeline.recipe->sources[0]=std::move(program);
        pipeline.perVertex[0]=true;pipeline.stride[0]=16;
        slots.vb[0]=buffer(9);
        for (u32 i=0;i<9;++i) {
            set(slots.vb[0],i,{float(i),-float(i),2,1});
            set(palette,i,{1,0,1,float(i)});
        }
        set(frame,0,{2,3,2,1});set(actor,0,{0,-1,1,1});set(poses,0,{1,0,0,1});
        slots.vsCB[2]=poses;slots.vs[0]=palette;
        input.knownTargets=input.fullTargetViewport=input.depth=true;
        input.targetWidth=1600;input.targetHeight=900;input.outputs=3;
        input.resolve=[&](std::string_view slot) {
            if (slot=="vs-cb0") return frame;
            if (slot=="vs-cb1") return actor;
            if (slot=="vs-cb2") return poses;
            if (slot=="vs-t0") return palette;
            return View{};
        };
        target.data->privateColor=target.data->image=true;
        target.data->width=8;target.data->height=4;target.data->layers=1;
        target.data->format="r32g32b32a32_float";
        CHECK(vk::upload(slots.vb[0].read(),original));
        state.vb[0].buffer=original.buffer;
    }
    ~Game(){vk::release(original);}

    Pixels read(const View &image) const {
        Compute cs;
        cs.inputs[0]=image;cs.uav[0]=buffer(32);cs.groups={1,1,1};
        CHECK(vk::rt->kernels.execute(root/"consume.hlsl",cs));
        Pixels result;
        std::memcpy(result.data(),cs.uav[0].read().data(),sizeof(result));
        return result;
    }

    void ranges() {
        // The largest first vertex is greater than 65535. The atlas also
        // uses offsets that do not coincide with the source vertex index.
        constexpr u32 count=126423;
        Slots full;
        full.vb[0]=buffer(count);full.vs[0]=buffer(count);full.vsCB[2]=poses;
        auto positions=full.vb[0].write(),bones=full.vs[0].write();
        for (u32 i=0;i<count;++i) {
            const Pixel p{float(i),-float(i),2,1},b{1,0,1,float(i)};
            std::memcpy(positions.data()+16*i,p.data(),16);
            std::memcpy(bones.data()+16*i,b.data(),16);
        }
        const DrawSlots bindings(full);
        std::ofstream(root/"atlas.hlsl")<<R"(
            Texture2D<float4> projected:register(t0);
            RWStructuredBuffer<float4> values:register(u0);
            [numthreads(64,1,1)] void main(uint i:SV_DispatchThreadID) {
                uint w,h;projected.GetDimensions(w,h);
                if (i<w*h) values[i]=projected.Load(int3(i%w,i/w,0));
            })";
        auto check=[&](u32 width,u32 height,std::initializer_list<std::array<u32,3>> ranges) {
            auto atlas=target.copy();
            atlas.data->texture.reset();
            atlas.data->width=width;atlas.data->height=height;
            std::vector<Pixel> wanted(width*height);
            vk::ProjectionCall call(state,pipeline);
            for (const auto [n,first,offset]:ranges) {
                CHECK(call.project(input,bindings,{n,first,0},atlas,offset));
                for (u32 i=0;i<n;++i) wanted.at(offset+i)=expected(first+i);
            }
            call.commit();
            Compute cs;
            cs.inputs[0]=atlas;cs.uav[0]=buffer(width*height);cs.groups={(width*height+63)/64,1,1};
            CHECK(vk::rt->kernels.execute(root/"atlas.hlsl",cs));
            const auto actual=cs.uav[0].read();
            CHECK(actual.size()==wanted.size()*16 && !std::memcmp(actual.data(),wanted.data(),actual.size()));
            std::cout<<"Atlas "<<width<<"x"<<height<<" ranges="<<ranges.size()
                     <<" comparedBytes="<<actual.size()<<" exact=1\n";
        };
        check(512,247,{{11540,103110,103110},{11540,114650,114650}});
        check(256,153,{{39046,0,0}});
        check(512,77,{{39046,0,0}});
        check(512,616,{{39046,0,0},{39046,0,7*39424}});
        check(512,247,{{42281,5242,5242},{6592,73400,73400},{23118,79992,79992}});
        check(512,17,{{7031,0,0}});
    }

    // Pass an optional local directory containing one of the two reviewed
    // shader pairs. No third-party shader source is shipped by this test.
    void script(const fs::path &directory,std::string prefix) {
        const auto mods=fs::path("projection-case/scripts/Mods");
        fs::create_directories(mods);
        const bool real=!directory.empty();
        for (const auto name:{"GS","PS"}) {
            const auto dest=mods/(std::string(name)+".hlsl");
            if (real) fs::copy_file(directory/(prefix+"_Project"+name+".hlsl"),dest,fs::copy_options::overwrite_existing);
            else std::ofstream(dest)<<"// unknown shader";
        }
        auto positions=slots.vb[0].read();
        std::ofstream(mods/"positions.buf",std::ios::binary).write(reinterpret_cast<const char *>(positions.data()),positions.size());
        std::ofstream(mods/"consume.hlsl")<<consumer;
        std::ofstream(mods/"test.ini")<<R"ini([Constants]
global $go=1
[TextureOverrideProbe]
hash=12345678
match_index_count=3
handling=skip
vb0=ref ResourcePosition
drawindexed=3,0,0
run=CustomShaderProject
run=CustomShaderRead
[ResourcePosition]
stride=16
filename=positions.buf
[ResourceProjected]
type=Texture2D
mode=mono
width=8
height=4
mips=1
array=1
msaa=1
msaa_quality=0
format=R32G32B32A32_FLOAT
bind_flags=render_target shader_resource
[CustomShaderProject]
gs=GS.hlsl
ps=PS.hlsl
hs=null
ds=null
topology=point_list
cull=none
scissor_enable=false
depth_enable=false
stencil_enable=false
depth_clip_enable=false
blend=add one zero
alpha=add one zero
mask[0]=15
if $go == 1
run=BuiltInCommandListUnbindAllRenderTargets
o0=set_viewport no_view_cache ref ResourceProjected
local $saved_x0=x0
local $saved_y0=y0
local $saved_z0=z0
local $saved_w0=w0
x0=8
y0=4
z0=7
w0=0
draw=3,2
x0=$saved_x0
y0=$saved_y0
z0=$saved_z0
w0=$saved_w0
endif
[ResourceHits]
type=RWStructuredBuffer
stride=16
array=32
[CustomShaderRead]
cs=consume.hlsl
cs-t0=no_view_cache ref ResourceProjected
cs-u0=no_view_cache ref ResourceHits
dispatch=1,1,1
)ini";
        Scripts vm;
        ScriptSetup setup(mods);
        CHECK(setup.needs_graphics()==real);
        CHECK(!setup.needs_graphics(false));
        setup.activate(vm);
        CHECK(vm.stats().projectionPasses==unsigned(real) && !vm.stats().invalid);
        unsigned samples=0;
        vm.set_dispatch([&](auto &file,Compute &cs) {
            CHECK(vk::rt->kernels.execute(file,cs));
            Pixels expectedPixels{};
            for (u32 i=0;i<3;++i) expectedPixels[7+i]=expected(2+i);
            const auto bytes=cs.uav[0].read();
            CHECK(bytes.size()==sizeof(Pixels) && !std::memcmp(bytes.data(),expectedPixels.data(),bytes.size()));
            ++samples;
            return true;
        });
        auto run=[&](bool enabled) {
            vk::ProjectionCall call(state,pipeline);
            auto draw=input;draw.projector=&call;
            draw.fullTargetViewport=enabled;
            auto out=vm.execute(draw);
            CHECK(out.failed==!real && out.skip==enabled && out.draws.size()==unsigned(enabled));
            if (!real) CHECK(out.reason=="unsupported graphics stage");
            if (enabled) call.commit();
        };
        run(false);
        CHECK(!samples);
        if (real) {
            run(true);
            CHECK(samples==1);
            std::ofstream(mods/"PS.hlsl",std::ios::app)<<"\n// changed";
            vm.load(mods);
            CHECK(!vm.stats().projectionPasses);
            std::cout<<"Verified "<<prefix<<" from INI through same-draw GPU consumer.\n";
        }
    }

    void project() {
        const DrawSlots bindings(slots);
        const Draw first{3,2,0},second{2,4,0};
        Pixels wanted{};
        for (u32 i=0;i<3;++i) wanted[7+i]=expected(2+i);
        {
            vk::ProjectionCall run(state,pipeline);
            CHECK(run.project(input,bindings,first,target,7));
            CHECK(read(target)==wanted);
            run.commit();
        }
        auto pinned=target.record();
        auto updated=wanted;
        updated[18]=expected(4);updated[19]=expected(5);
        {
            vk::ProjectionCall run(state,pipeline);
            CHECK(run.project(input,bindings,second,target,18));
            CHECK(read(target)==updated && read(pinned)==wanted);
            // No commit simulates a failure later in the same script.
        }
        CHECK(target.data->texture==pinned.data->texture && read(target)==wanted);
        {
            vk::ProjectionCall run(state,pipeline);
            CHECK(run.project(input,bindings,second,target,18));
            run.commit();
        }
        CHECK(read(target)==updated && read(pinned)==wanted);

        const auto draws=vk::rt->metrics.privateDraws;
        const auto old=target.data->texture;
        auto refused=[&](const DrawSlots &b) {
            vk::ProjectionCall run(state,pipeline);
            CHECK(!run.project(input,b,first,target,7));
            CHECK(target.data->texture==old);
        };
        vk::rt->geometryShader=false;refused(bindings);vk::rt->geometryShader=true;
        vk::rt->queues.emplace(vk::rt->privateQueue,0);refused(bindings);vk::rt->queues.clear();
        input.fullTargetViewport=false;refused(bindings);input.fullTargetViewport=true;
        Input copy=input;input.resolve={};refused(bindings);input=copy;
        auto missing=bindings;missing.vb[0]={};refused(missing);
        auto shortStream=bindings;shortStream.vb[0]=buffer(2);refused(shortStream);
        auto unbound=bindings;unbound.bind(DrawSlots::VertexViews,0,View{nullptr,0,0,-2});refused(unbound);
        auto unproved=bindings;
        auto game=buffer(1);game.data->gameMemory=true;
        unproved.bind(DrawSlots::VertexConstants,0,game);refused(unproved);
        pipeline.vs.t[0].readOnly=false;refused(bindings);pipeline.vs.t[0].readOnly=true;
        CHECK(vk::rt->metrics.privateDraws==draws && read(target)==updated);
        vk::reload_graphics(false);
        CHECK(!vk::rt->projection);
        CHECK(read(pinned)==wanted && read(target)==updated);
        refused(bindings); // the new pool cannot mutate a prior generation
    }
};
}

int wmain(int argc,wchar_t **argv) {
    try {
        fs::create_directories(root);
        std::ofstream(root/"consume.hlsl")<<consumer;
        ttl_test::Diagnostics diagnostics;
        for (bool pointSize:{false,true}) {
            ttl_test::Device d;
            VkPhysicalDeviceFeatures features{};
            features.geometryShader=VK_TRUE;
            features.shaderTessellationAndGeometryPointSize=pointSize;
            d.open(diagnostics,&features);
            Registry registry(d,pointSize);
            Game game;
            std::cout<<"Geometry point size feature="<<pointSize<<'\n';
            game.project();
            if (pointSize) game.ranges();
            game.script({},{});
            if (argc==2) {
                const fs::path resources=argv[1];
                game.script(resources/"KayFlex","KF");
                game.script(resources/"STK"/"G012","STK");
                game.script(resources/"STK"/"G013","STK");
            }
        }
        CHECK(!diagnostics.errors);
        std::cout<<"Validation errors="<<diagnostics.errors<<" warnings="<<diagnostics.warnings<<'\n';
        std::cout<<"Verified clip coordinates, disjoint writes, snapshots, rollback and fallback on Vulkan.\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
