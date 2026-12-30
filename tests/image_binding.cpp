#include "vulkan/runtime_state.h"
#include "vulkan/draw/packet.h"
#include "vulkan/hooks.h"
#include <fstream>
#include <iostream>

using namespace ef;
using namespace ef::vk;
#define CHECK(test) do {if (!(test)) {std::cerr<<"Failed "<<__LINE__<<": " #test "\n";return 1;}} while (0)
namespace {
template<class T> T handle(uintptr_t n){return reinterpret_cast<T>(n);}
u32 writes{},copies{},allocated{},copyRegions{};
VkImageView image{};
VkDescriptorBufferInfo uniform{};

int filtered_upload() {
    auto runtime=std::make_unique<Runtime>();
    rt=runtime.get();
    active=handle<VkDevice>(1);
    api.CmdCopyBufferToImage=[](VkCommandBuffer,VkBuffer,VkImage,VkImageLayout,u32,const VkBufferImageCopy *){};
    auto pixels=Bytes(8*8*4,128);
    for (size_t i=3;i<pixels.size();i+=4) pixels[i]=255;
    const auto cmd=handle<VkCommandBuffer>(3);
    const auto buffer=handle<VkBuffer>(4);
    const auto memory=handle<VkDeviceMemory>(5);
    auto &region=rt->buffers[buffer];
    region.memory=memory;region.serial=42;region.size=pixels.size();
    rt->mapped[memory]={pixels.data(),0,pixels.size()};
    const auto texture=handle<VkImage>(6),stale=handle<VkImage>(7);
    for (auto img:{texture,stale}) {
        auto &info=rt->desc.images[img];
        info={8,8,1,28,0,55};info.sampledUpload=true;info.layers=1;
    }
    VkBufferImageCopy copy{};
    copy.imageExtent={8,8,1};
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    auto upload=[&](VkImage image){
        onCmdCopyBufferToImage(cmd,buffer,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    };
    upload(texture);upload(stale);
    CHECK(!rt->desc.images.at(texture).difference);

    CommandState state;
    GraphicsPipeline layout;
    const auto set=state.sets[0].set=handle<VkDescriptorSet>(8);
    auto &src=rt->desc.sets[set];
    src.shape=std::make_shared<SetShape>();
    src.shape->bindings.push_back({0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,0});
    auto view=src.values[0].image.imageView=handle<VkImageView>(9);
    auto &descriptor=rt->desc.imageViews[view];
    descriptor={texture,28,0,71,0,1,1,{}};
    layout.ps.t.push_back({0,0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE});
    layout.ps.t[0].sampled2D=true;
    auto read=[&]{return binding_view(state,layout,"ps-t0");};
    auto initial=read();
    CHECK(initial.data && !initial.data->differenceFormat);
    const auto mods=std::filesystem::path("filter-upload-case/Mods");
    std::filesystem::create_directories(mods);
    std::ofstream(mods/"test.ini")<<R"([FilterGray]
match_dhash=00ff00ff00ffffff
match_confidence=1
[TextureOverrideBody]
hash=11223344
match_index_count=3
ps-t[FilterGray]=ref ResourceRed
drawindexed=3,0,0
[ResourceRed]
type=Texture2D
width=2
height=2
)";
    rt->scripts.load(mods);
    auto recovered=read();
    CHECK(recovered.data && recovered.data->differenceFormat==28 &&
          recovered.data->imageDifference==0x00ff00ff00ffffffull);
    Input request{0x11223344,3};
    request.pixelViews=1;
    request.resolve=[&](std::string_view name){return binding_view(state,layout,name);};
    auto result=rt->scripts.execute(request);
    CHECK(!result.failed && result.draws.size()==1);
    auto &replacement=result.draws[0].slots.get(DrawSlots::PixelViews,0);
    CHECK(replacement.data && replacement.data->width==2);

    // The same upload also supports an sRGB view. Component swizzles and
    // a staging range reused before a filter was enabled cannot be trusted.
    descriptor.format=29;
    CHECK(read().data->imageDifference==0x000700070007ffffull);
    descriptor.components.r=VK_COMPONENT_SWIZZLE_B;
    CHECK(!read().data->differenceFormat);
    descriptor.components={};descriptor.format=28;
    std::fill(pixels.begin(),pixels.end(),255);
    descriptor.image=stale;
    CHECK(!read().data->differenceFormat);
    descriptor.image=texture;
    upload(texture);
    CHECK(read().data->imageDifference==UINT64_MAX);
    copy.imageExtent.width=4;
    upload(texture);
    CHECK(!read().data->differenceFormat);
    copy.imageExtent.width=8;
    upload(texture);
    CHECK(read().data->imageDifference==UINT64_MAX);
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    onCmdClearColorImage([](VkCommandBuffer,VkImage,VkImageLayout,const VkClearColorValue *,u32,
                            const VkImageSubresourceRange *){},cmd,texture,VK_IMAGE_LAYOUT_GENERAL,nullptr,1,&range);
    CHECK(!read().data->differenceFormat);
    region.transferDst=true;
    upload(texture);
    CHECK(!read().data->differenceFormat);
    active=nullptr;
    return 0;
}

int copy_runs() {
    auto runtime=std::make_unique<Runtime>();
    rt=runtime.get();
    const auto device=handle<VkDevice>(1);
    active=device;
    api.CreateDescriptorSetLayout=[](VkDevice,const VkDescriptorSetLayoutCreateInfo *,
                                      const VkAllocationCallbacks *,VkDescriptorSetLayout *out) {
        static uintptr_t id=1;
        *out=handle<VkDescriptorSetLayout>(++id);
        return VK_SUCCESS;
    };
    api.DestroyDescriptorSetLayout=[](VkDevice,VkDescriptorSetLayout,const VkAllocationCallbacks *) {};
    std::array<VkDescriptorSetLayoutBinding,9> bindings{};
    for (u32 i=0;i<bindings.size();++i)
        bindings[i]={i,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount=u32(bindings.size());
    ci.pBindings=bindings.data();
    auto range=[&](u32 first,u32 last) {
        VkDescriptorSetLayout layout{};
        if (onCreateDescriptorSetLayout(device,&ci,nullptr,&layout)!=VK_SUCCESS) return false;
        const auto run=rt->desc.shapes.at(layout)->copyRun;
        onDestroyDescriptorSetLayout(device,layout,nullptr);
        return run.first==first && run.last==last;
    };
    CHECK(range(0,8));
    const auto middle=bindings[4];
    bindings[4].stageFlags=VK_SHADER_STAGE_VERTEX_BIT;
    CHECK(range(0,3));
    bindings[4]=middle;bindings[4].descriptorCount=2;
    CHECK(range(0,3));
    bindings[4]=middle;bindings[4].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    CHECK(range(0,3));
    bindings[4]=middle;
    VkDescriptorSetLayoutBindingFlagsCreateInfo flags{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    ci.pNext=&flags;
    CHECK(range(0,0));
    ci.pNext=nullptr;
    for (auto &b:bindings) b.binding+=252;
    CHECK(range(252,255));
    auto sampler=handle<VkSampler>(42);
    bindings.back().descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings.back().pImmutableSamplers=&sampler;
    CHECK(range(0,0));
    active=nullptr;
    return 0;
}

int packet_sequence() {
    // Compare the state observed at every draw with the independent path,
    // including the game state after the last packet.
    struct State {
        VkPipeline pipeline{};
        VkBuffer vertex{},index{};
        VkDescriptorSet set{};
        VkDeviceSize vbOffset{},stride{},ibOffset{},size{};
        VkIndexType type{};
        u32 dynamic{};
        float blend{};
        VkDeviceSize vbSize{};
        bool operator==(const State &) const=default;
    };
    static State state;
    static u32 binds;
    static std::vector<VkDescriptorSet> extra;
    static std::vector<std::pair<u32,State>> trace;
    CommandState game;
    GraphicsPipeline layout;
    layout.layout=std::make_shared<PipelineLayout>();
    game.pipeline=handle<VkPipeline>(1);
    game.sets[0].set=handle<VkDescriptorSet>(2);
    game.sets[0].offsets={100};
    game.vb[0]={handle<VkBuffer>(3),12};
    game.strides[0]=12;game.sized[0]=true;game.sizes[0]=512;
    game.ib={handle<VkBuffer>(4),2};
    game.indexSize=256;
    game.type=VK_INDEX_TYPE_UINT16;
    game.blendConstants=std::array<float,4>{1};
    layout.dynamicBlend=true;
    const State original{game.pipeline,game.vb[0].buffer,game.ib.buffer,game.sets[0].set,
                         12,12,2,256,game.type,100,1,512};
    api.CmdBindPipeline=[](VkCommandBuffer,VkPipelineBindPoint,VkPipeline p) {state.pipeline=p;++binds;};
    api.CmdBindDescriptorSets=[](VkCommandBuffer,VkPipelineBindPoint,VkPipelineLayout,u32,u32,
                                 const VkDescriptorSet *sets,u32,const u32 *offsets) {
        if (!offsets) {extra.push_back(*sets);++binds;return;}
        state.set=*sets;state.dynamic=*offsets;++binds;
    };
    game.bindVertices2=[](VkCommandBuffer,u32,u32,const VkBuffer *v,const VkDeviceSize *offsets,
                          const VkDeviceSize *sizes,const VkDeviceSize *strides) {
        state.vbSize=sizes?*sizes:0;
        state.vertex=*v;state.vbOffset=*offsets;state.stride=*strides;++binds;
    };
    game.bindIndex2=[](VkCommandBuffer,VkBuffer b,VkDeviceSize offset,VkDeviceSize size,VkIndexType t) {
        state.index=b;state.ibOffset=offset;state.size=size;state.type=t;++binds;
    };
    api.CmdBindIndexBuffer=[](VkCommandBuffer,VkBuffer b,VkDeviceSize offset,VkIndexType t) {
        state.index=b;state.ibOffset=offset;state.size=0;state.type=t;++binds;
    };
    api.CmdSetBlendConstants=[](VkCommandBuffer,const float *c) {state.blend=*c;++binds;};
    api.CmdDrawIndexed=[](VkCommandBuffer,u32,u32,u32 first,int,u32) {trace.emplace_back(first,state);};
    api.CmdDrawIndexedIndirect=[](VkCommandBuffer,VkBuffer,VkDeviceSize offset,u32,u32) {
        trace.emplace_back(u32(offset),state);
    };
    const auto cmd=handle<VkCommandBuffer>(3);
    std::array<BatchDraw,8> batch;
    u32 sequence=0;
    for (auto &d:batch) {
        d.pipeline=handle<VkPipeline>(10);
        d.ib={handle<VkBuffer>(11),16};d.type=VK_INDEX_TYPE_UINT32;
        d.vb[0]={handle<VkBuffer>(12),40};d.stride[0]=20;
        d.sets.push_back({0,game.sets[0].set,handle<VkDescriptorSet>(13),{200}});
        d.draw.first=++sequence;
    }
    auto compare=[&](bool identical) {
        state=original;
        trace.clear();
        extra.clear();
        binds=0;
        for (const auto &d:batch) record_packet(cmd,game,layout,d);
        CHECK(state==original && trace.size()==batch.size());
        const auto ref=trace;
        const auto extraRef=extra;
        const auto separate=binds;
        trace.clear();
        extra.clear();
        binds=0;
        record_packets(cmd,game,layout,{});
        record_packets(cmd,game,layout,batch);
        CHECK(state==original && trace==ref && extraRef==extra);
        CHECK(identical?(separate==64 && binds==8):binds<separate);
        return 0;
    };
    CHECK(!compare(true));
    batch[2].sets[0].offsets[0]=204;
    batch[3].stride[0]=24;
    batch[4].ib.offset=32;
    batch[4].indirect={handle<VkBuffer>(20),64};
    batch[5].type=VK_INDEX_TYPE_UINT16;
    batch[6].blendConstants=std::array<float,4>{0.5f};
    batch[7].pipeline=handle<VkPipeline>(15);
    CHECK(!compare(false));
    batch[1].extra=handle<VkDescriptorSet>(27);
    batch[2].extra=handle<VkDescriptorSet>(28);
    batch[3].vb[0]={};batch[3].stride[0]=0;
    batch[4].sets.clear();
    batch[5].ib={};
    CHECK(!compare(false));
    for (auto &draw:batch) {
        draw=batch.front();
        draw.vb[0].offset+=++sequence;
        draw.sets[0].offsets[0]+=sequence;
        draw.ib.offset+=sequence;
    }
    CHECK(!compare(false));
    // Only the changing VB, IB and descriptor offsets need new binds.
    CHECK(binds==8+3*(batch.size()-1));
    return 0;
}

int retained_owners() {
    Recording recording;
    auto value=std::make_shared<u32>(3);
    recording.pin(value);
    recording.pin(value);
    CHECK(recording.pins.size()==1 && value.use_count()==2);
    // An alias with another control block still needs its own strong pin.
    auto other=std::make_shared<u32>(9);
    std::shared_ptr<u32> alias(other,value.get());
    recording.pin(alias);
    CHECK(recording.pins.size()==2 && other.use_count()==3);
    recording.pins.clear();
    recording.pin(alias);
    CHECK(recording.pins.size()==1 && other.use_count()==3);
    return 0;
}

int packet_bindings() {
    CommandState state;
    GraphicsPipeline layout;
    layout.layout=std::make_shared<PipelineLayout>();
    BatchDraw draw;
    draw.nonIndexed=true;
    // A gap and a large offset list both split a run of descriptor sets.
    for (u32 i:{0,1,3,4,5}) {
        auto &original=state.sets[i];
        original.set=handle<VkDescriptorSet>(10+i);
        original.offsets.assign(i==4?48:i==0?2:1,100+i);
        auto &edit=draw.sets.emplace_back(i,original.set,handle<VkDescriptorSet>(20+i));
        edit.offsets.assign(original.offsets.size(),200+i);
    }
    for (u32 i:{0,1,2,3,5}) {
        state.vb[i]={handle<VkBuffer>(10+i),100+i};
        draw.vb[i]={handle<VkBuffer>(20+i),200+i};
    }
    state.sized[1]=true;state.sizes[1]=4096;
    state.strides[2]=12;state.strides[3]=20;
    draw.stride[2]=16;draw.stride[3]=24;
    static bool drawn=false,valid=true;
    static u32 sets[2]{},vertices[2]{};
    api.CmdBindDescriptorSets=[](VkCommandBuffer,VkPipelineBindPoint,VkPipelineLayout,u32 first,u32 count,
                                 const VkDescriptorSet *handles,u32 n,const u32 *offsets) {
        ++sets[drawn];
        valid&=first==0?count==2 && n==3 && offsets[0]==offsets[1] && offsets[2]==offsets[1]+1:
            count==1 && first>=3 && first<=5 && n==(first==4?48:1);
        for (u32 i=0;i<count;++i) valid&=handles[i]==handle<VkDescriptorSet>((drawn?10:20)+first+i);
        valid&=n && offsets[0]==(drawn?100:200)+first && (first!=4 || offsets[n-1]==offsets[0]);
    };
    state.bindVertices2=[](VkCommandBuffer,u32 first,u32 count,const VkBuffer *buffers,const VkDeviceSize *offsets,
                           const VkDeviceSize *sizes,const VkDeviceSize *strides) {
        ++vertices[drawn];
        for (u32 i=0;i<count;++i)
            valid&=buffers[i]==handle<VkBuffer>((drawn?10:20)+first+i) && offsets[i]==(drawn?100:200)+first+i;
        if (first==2) valid&=count==2 && strides && strides[0]==(drawn?12:16) && strides[1]==(drawn?20:24) && !sizes;
        else if (first==1) valid&=drawn && count==1 && sizes && *sizes==4096 && !strides;
        else valid=false;
    };
    api.CmdBindVertexBuffers=[](VkCommandBuffer,u32 first,u32 count,const VkBuffer *buffers,const VkDeviceSize *offsets) {
        ++vertices[drawn];
        valid&=(first==0 && count==(drawn?1:2)) || (first==5 && count==1);
        for (u32 i=0;i<count;++i)
            valid&=buffers[i]==handle<VkBuffer>((drawn?10:20)+first+i) && offsets[i]==(drawn?100:200)+first+i;
    };
    api.CmdDraw=[](VkCommandBuffer,u32,u32,u32,u32) {drawn=true;};
    record_packet(handle<VkCommandBuffer>(3),state,layout,draw);
    CHECK(drawn && valid && sets[0]==4 && sets[1]==4 && vertices[0]==3 && vertices[1]==4);
    return 0;
}
}

int main() {
    CHECK(filtered_upload()==0);
    CHECK(copy_runs()==0);
    auto runtime=std::make_unique<Runtime>();
    rt=runtime.get();
    api.AllocateDescriptorSets=[](VkDevice,const VkDescriptorSetAllocateInfo *,VkDescriptorSet *out){
        *out=handle<VkDescriptorSet>(2+allocated++);return VK_SUCCESS;
    };
    api.UpdateDescriptorSets=[](VkDevice,u32 count,const VkWriteDescriptorSet *w,u32 n,const VkCopyDescriptorSet *c) {
        for (u32 i=0;i<count;++i) {
            writes|=1u<<w[i].dstBinding;
            if (w[i].pImageInfo) image=w[i].pImageInfo->imageView;
            if (w[i].pBufferInfo) uniform=*w[i].pBufferInfo;
        }
        copyRegions=n;
        for (u32 i=0;i<n;++i)
            for (u32 j=0;j<c[i].descriptorCount;++j) copies|=1u<<(c[i].dstBinding+j);
    };
    CommandState state;
    GraphicsPipeline layout;
    layout.layout=std::make_shared<PipelineLayout>();
    const auto cmd=handle<VkCommandBuffer>(3);
    const auto set=state.sets[0].set=handle<VkDescriptorSet>(1);
    auto &src=rt->desc.sets[set];
    src.shape=std::make_shared<SetShape>();
    rt->recordings[cmd].setPools[src.shape->replica].remaining=32;
    for (u32 i=0;i<3;++i) {
        constexpr auto type=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        src.shape->bindings.push_back({i,type,1,i});
        auto view=handle<VkImageView>(10+i);
        src.values[i].image.imageView=view;
        rt->desc.imageViews[view].serial=100+i;
        Register r{0,i,type};
        r.sampled2D=i!=1;
        if (!r.sampled2D) r.imageKind=Register::Volume;
        layout.ps.t.push_back(r);
    }
    auto &input=layout.ps.t;
    Slots slots;
    auto &donor=slots.ps[0];
    donor.data=std::make_shared<Data>();
    donor.data->image=true;
    donor.data->imageViewSerial=102;
    donor.original=DrawSlots::source_slot(DrawSlots::PixelViews,2);
    auto &local=slots.ps[1];
    local.data=std::make_shared<Data>();
    local.data->image=true;
    local.data->width=local.data->height=2;
    const Register *rejected=nullptr;
    auto bind=[&] {
        BatchDraw draw;
        writes=copies=0;image=nullptr;
        local.data->before_write();
        ++src.version;
        const auto result=prepare_sets(cmd,state,layout,DrawSlots(slots),draw,nullptr);
        rejected=draw.rejectedSlot;
        return result;
    };
    // The legal game REF is written, the unrelated volume is copied.
    CHECK(bind() && !rejected && writes==1 && copies==6 && image==src.values[2].image.imageView);
    local.data->privateColor=true;
    CHECK(bind() && writes==1 && copies==6);
    local.data->privateColor=false;
    for (auto kind:{Register::PlaneArray,Register::Cube,Register::Line,Register::Multisample}) {
        input[1].imageKind=kind;
        CHECK(bind() && writes==1 && copies==6);
    }
    input[1].type=src.shape->bindings[1].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    CHECK(bind() && writes==1 && copies==6);
    input[1].type=src.shape->bindings[1].descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    input[1].descriptors=2;
    CHECK(!bind());
    input[1].descriptors=1;
    local.data->imageViewSerial=123;
    CHECK(!bind());
    local.data->imageViewSerial=0;
    local.data->gamePixels=[](ImagePixels*){return false;};
    CHECK(!bind());
    local.data->gamePixels={};
    // A game volume donor still works and retains its exact image view.
    input[1].imageKind=Register::Volume;
    input[0]=input[1];input[0].binding=0;
    slots.ps[0]={};
    local.original=DrawSlots::source_slot(DrawSlots::PixelViews,0);
    local.data->imageViewSerial=100;
    CHECK(bind() && writes==2 && copies==5 && image==src.values[0].image.imageView);
    // With no compute device, a real 2D upload must still report failure.
    local.original=-1;local.data->imageViewSerial=0;
    input[1].imageKind=Register::Other;
    CHECK(!bind());
    input[1].sampled2D=true;
    CHECK(!bind() && rejected==&input[1] && rejected->set==0 && rejected->binding==1 &&
          rejected->type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE && rejected->dimension()==Register::Plane);

    // More replacements than fit in either local arena. Supply them in
    // reverse order, leaving the donor and a dynamic game binding intact.
    ++src.version;
    src.shape->dynamicCount=1;
    state.sets[0].offsets={256};
    DrawSlots many(Slots{});
    for (u32 i=3;i<31;++i) {
        auto r=input[2];r.binding=i;
        input.push_back(r);
        src.shape->bindings.push_back({i,r.type,1,i});
        src.values[i]=src.values[2];
    }
    src.shape->bindings.push_back({31,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,31});
    View ref;
    ref.data=std::make_shared<Data>();
    ref.data->image=true;
    ref.data->imageViewSerial=102;
    ref.original=DrawSlots::source_slot(DrawSlots::PixelViews,2);
    src.shape->copyRun={0,30};
    {
        DrawSlots split(Slots{});
        split.bind(DrawSlots::PixelViews,17,ref);
        split.bind(DrawSlots::PixelViews,10,ref);
        BatchDraw draw;
        writes=copies=copyRegions=0;
        CHECK(prepare_sets(cmd,state,layout,split,draw,nullptr));
        // Three image spans and the following unmodified dynamic binding.
        CHECK(writes==((1u<<10)|(1u<<17)) && copies==~writes && copyRegions==4);
    }
    for (u32 i=30;i>=3;--i) many.bind(DrawSlots::PixelViews,i,ref);
    BatchDraw first,second,third;
    writes=copies=0;
    CHECK(prepare_sets(cmd,state,layout,many,first,nullptr));
    CHECK(writes==0x7ffffff8 && copies==0x80000007 && image==src.values[2].image.imageView);
    CHECK(first.sets.size()==1 && first.sets[0].original==set);
    state.sets[0].offsets[0]=512;
    writes=copies=0;
    CHECK(prepare_sets(cmd,state,layout,many,second,nullptr));
    CHECK(!writes && !copies && second.sets.size()==1 && second.sets[0].replacement==first.sets[0].replacement);
    CHECK(first.sets[0].offsets[0]==256 && second.sets[0].offsets[0]==512);
    // Losing one source must invalidate reuse and copy the game binding.
    many.bindings.front().view.original=DrawSlots::source_slot(DrawSlots::PixelViews,1);
    CHECK(prepare_sets(cmd,state,layout,many,third,nullptr));
    CHECK(writes==0x3ffffff8 && copies==0xc0000007 && third.sets[0].replacement!=first.sets[0].replacement);

    // Interleaved sets can use the same binding number. Emit in set order,
    // with one offset list per edit even when the two donors are identical.
    {
        state.sets[1]={set,{768}};
        auto extra=input[3];extra.set=1;
        input.push_back(extra);
        DrawSlots mixed(Slots{});
        mixed.bind(DrawSlots::PixelViews,31,ref);
        mixed.bind(DrawSlots::PixelViews,3,ref);
        mixed.bind(DrawSlots::PixelViews,4,ref);
        alignas(std::max_align_t) std::byte storage[256];
        std::pmr::monotonic_buffer_resource arena(storage,sizeof storage,std::pmr::null_memory_resource());
        BatchDraw draw(&arena);
        CHECK(prepare_sets(cmd,state,layout,mixed,draw,nullptr));
        CHECK(draw.sets.size()==2 && draw.sets[0].slot==0 && draw.sets[1].slot==1);
        CHECK(draw.sets[0].offsets==state.sets[0].offsets && draw.sets[1].offsets==state.sets[1].offsets);
        CHECK(draw.sets[0].replacement!=draw.sets[1].replacement);
        input.pop_back();
    }

    // Every draw brings a new instance record. Only its offset may change,
    // and the 64 KiB binding behind it reads as zero in any draw order.
    constexpr size_t slot=65536;
    Bytes memory(4*slot,0xcd);
    auto &recording=rt->recordings[cmd];
    auto &page=recording.windows.emplace_back();
    page.buffer=handle<VkBuffer>(77);page.ptr=memory.data();page.capacity=memory.size();page.slot=slot;
    for (size_t i=0;i<4;++i) page.ranges.put(page.ptr,i*slot,slot,{});
    page.ranges.rewind(true);
    const Register constants{0,31,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,slot};
    layout.vs.cb={constants};
    layout.ps.cb={constants};
    layout.vs.cb.front().size=128;
    auto record=[&](unsigned char value) {
        View v{std::make_shared<Data>()};
        v.data->stride=16;v.data->bytes=std::make_shared<Bytes>(256,value);
        DrawSlots one(Slots{});
        one.bind(DrawSlots::VertexConstants,0,v);
        // One shared binding must use the vertex record but the larger
        // pixel-stage window, despite the conflicting pixel data.
        View pixel{std::make_shared<Data>()};
        pixel.data->bytes=std::make_shared<Bytes>(256,0xff);
        one.bind(DrawSlots::PixelConstants,0,pixel);
        BatchDraw draw;
        writes=0;
        if (!prepare_sets(cmd,state,layout,one,draw,nullptr) || draw.sets.size()!=1) return BatchDraw::Set{};
        return draw.sets.front();
    };
    const auto r1=record(1);
    CHECK(r1.replacement && writes==0x80000000 && uniform.buffer==page.buffer && !uniform.offset && uniform.range==slot);
    const auto r2=record(2);
    CHECK(r2.replacement==r1.replacement && !writes && r1.offsets==std::vector<u32>{0} && r2.offsets==std::vector<u32>{slot});
    CHECK(memory[slot]==2 && memory[slot+255]==2 && !memory[slot+256] && !memory[2*slot-1]);
    CHECK(rt->metrics.streamBytes==512 && recording.pages.empty());
    // An older set is still known after another one was built in between.
    BatchDraw other,again;
    CHECK(prepare_sets(cmd,state,layout,many,other,nullptr) && other.sets[0].replacement!=r1.replacement);
    CHECK(record(3).replacement==r1.replacement);
    ++src.version;
    CHECK(record(4).replacement!=r1.replacement);

    // Image facts belong to one version of the set and of the registries.
    {
        auto &images=rt->desc.images;
        const auto a=handle<VkImage>(200),b=handle<VkImage>(201);
        images[a]={512,512,1,98,0x1111,1};
        images[b]={4,4,1,99,0x2222,2};
        rt->desc.imageViews[src.values[2].image.imageView]={a,0,0,102};
        const auto other=handle<VkImageView>(50);
        rt->desc.imageViews[other]={b,29,0,103};
        ++rt->desc.imageRevision;
        input[2].sampled2D=true;
        auto facts=[&] {
            Input in{};
            material_bindings(state,layout,in);
            return in.imageHashes[2];
        };
        CHECK(facts()==0x1111 && layout.materialFormats[2]==98);
        images[a].hash=0x3333;
        ++rt->desc.imageRevision;
        CHECK(facts()==0x3333);
        // A placeholder reports its hash without replacing the format.
        src.values[2].image.imageView=other;
        ++src.version;
        CHECK(facts()==0x2222 && layout.materialFormats[2]==98);
        images.erase(b);
        ++rt->desc.imageRevision;
        CHECK(!facts());
    }
    CHECK(!packet_bindings());
    CHECK(!packet_sequence());
    CHECK(!retained_owners());
    std::cout<<"preserved incompatible slots and compatible game views\n";
}
