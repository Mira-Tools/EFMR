#include "rig/retarget.h"
#include "vulkan/runtime_state.h"
#include "vulkan/draw/packet.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>

using namespace ef;
using rig::SourceBone;
using rig::TargetBone;
using rig::TargetNode;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while (0)

namespace {
// The reference works on separate positions, quaternions and sizes in double
// precision, so it shares no step with the matrices under test.
struct Quat {double x{},y{},z{},w=1;};
struct Vec {double x{},y{},z{};};
struct Trs {Vec p;Quat q;double s=1;};
Quat operator*(Quat a,Quat b) {
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}
Quat conj(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
Vec operator+(Vec a,Vec b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
Vec operator-(Vec a,Vec b) {return {a.x-b.x,a.y-b.y,a.z-b.z};}
Vec operator*(Vec a,double s) {return {a.x*s,a.y*s,a.z*s};}
Vec turn(Quat q,Vec v) {
    const auto r=q*Quat{v.x,v.y,v.z,0}*conj(q);
    return {r.x,r.y,r.z};
}
Trs operator*(const Trs &a,const Trs &b) {return {a.p+turn(a.q,b.p*a.s),a.q*b.q,a.s*b.s};}
Trs inverse(const Trs &a) {
    const auto q=conj(a.q);
    return {turn(q,a.p*-1)*(1/a.s),q,1/a.s};
}
using Rows=std::array<double,12>;
Rows rows(const Trs &t) {
    const auto x=turn(t.q,{t.s,0,0}),y=turn(t.q,{0,t.s,0}),z=turn(t.q,{0,0,t.s});
    return {x.x,y.x,z.x,t.p.x, x.y,y.y,z.y,t.p.y, x.z,y.z,z.z,t.p.z};
}
std::array<float,12> narrow(const Rows &m,double scale=1) {
    std::array<float,12> out;
    for (size_t i=0;i<12;++i) out[i]=float(m[i]*scale);
    return out;
}

std::mt19937 dice(7);
double pick(double low,double high) {return std::uniform_real_distribution<double>(low,high)(dice);}
Quat spin(double most) {
    Quat q{pick(-most,most),pick(-most,most),pick(-most,most),1};
    const double n=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+1);
    return {q.x/n,q.y/n,q.z/n,1/n};
}
Trs anywhere(double scale=1) {return {{pick(-.4,.4),pick(-.1,.5),pick(-.3,.3)},spin(1),scale};}

// Parents of the game's bones. Zero, one and five have no matrix.
constexpr int parents[]{-1,0,1,2,3,2,5,3,6,2,9};
constexpr int count=int(std::size(parents));
bool measured(int bone) {return bone>1 && bone!=5;}
// Two components own the rest, in this order.
constexpr int owned[]{2,3,4,6, 7,8,9,10};
constexpr u32 split=4,palette=8;

struct Plan {int parent,source;u32 mode;double ratio;bool follows;};
// Every rule at least once, also below and beside changed parents.
constexpr Plan plans[]{
    {-1,0,TargetNode::Rest,0,false},   // a skeleton of its own
    {0,1,TargetNode::Limb,0,false},
    {1,2,TargetNode::Hips,1.3,false},
    {2,3,TargetNode::Limb,0,false},
    {3,4,TargetNode::Limb,0,false},
    {2,6,TargetNode::Free,0,false},    // hung elsewhere, past the bone without a matrix
    {3,3,TargetNode::Free,0,true},     // an added bone that follows another
    {3,7,TargetNode::Same,0,false},    // unchanged below a changed one
    {7,8,TargetNode::Same,0,false},    // unchanged, but not below its own parent
    {5,-1,TargetNode::Rest,0,false},   // an added bone that stays
    {-1,0,TargetNode::Same,0,false},   // the game's own skeleton
    {10,1,TargetNode::Same,0,false},
    {11,2,TargetNode::Same,0,false},
    {12,9,TargetNode::Same,0,false},
    {13,10,TargetNode::Limb,0,false}}; // one changed bone at its end
constexpr int nodeCount=int(std::size(plans));

struct Case {
    std::array<Trs,count> rest,bind;
    std::array<Trs,nodeCount> own,from;
    std::vector<SourceBone> sources;
    std::vector<TargetNode> nodes;
    std::vector<TargetBone> bones;
    std::vector<Trs> skin;
    Case() {
        for (int i=0;i<count;++i) {
            rest[i]=anywhere(i==4?1.25:1);
            bind[i]=anywhere(); // a mesh is often bound in another pose than its rest pose
            int matrix=-1;
            for (u32 k=0;k<palette;++k) if (owned[k]==i) matrix=int(k);
            sources.push_back({narrow(rows(matrix<0?rest[i]:bind[i])),parents[i],matrix,{}});
        }
        for (int i=0;i<nodeCount;++i) {
            const auto &plan=plans[i];
            from[i]=plan.source<0?Trs{}:rest[plan.source];
            own[i]=plan.mode==TargetNode::Same?from[i]:anywhere(plan.mode==TargetNode::Free?1.5:1);
            if (plan.follows) own[i].q=from[i].q;
            const auto &t=own[i],&s=from[i];
            nodes.push_back({{float(t.p.x),float(t.p.y),float(t.p.z)},float(t.s),
                             {float(t.q.x),float(t.q.y),float(t.q.z),float(t.q.w)},
                             {float(s.p.x),float(s.p.y),float(s.p.z)},float(s.s),
                             {float(s.q.x),float(s.q.y),float(s.q.z),float(s.q.w)},
                             plan.parent,plan.source,plan.mode,float(plan.ratio)});
            skin.push_back(anywhere());
            bones.push_back({narrow(rows(skin.back())),i,{}});
        }
    }
};
// One frame of the game: world poses in the character's own space.
struct Frame {
    std::array<Trs,count> world;
    Frame(const Case &c,double most) {
        for (int i=0;i<count;++i) {
            auto local=c.rest[i];
            // A bone without a matrix is taken to rest. Only then the result can be exact.
            if (measured(i) && most>0) {
                local.q=local.q*spin(most);
                local.p=local.p+Vec{pick(-.1,.1),pick(-.1,.1),pick(-.1,.1)};
            }
            world[i]=parents[i]<0?local:world[parents[i]]*local;
        }
    }
};
// Mesh space is the character's space turned by a quarter about X.
const Trs lying{{},{std::sqrt(.5),0,0,std::sqrt(.5)},1};

std::vector<unsigned char> lane(const Case &c,const Frame &f,const Trs &space,double scale) {
    std::vector<unsigned char> out(palette*48);
    for (u32 k=0;k<palette;++k) {
        const auto m=narrow(rows(space*f.world[owned[k]]*inverse(c.bind[owned[k]])),scale);
        std::memcpy(out.data()+k*48,&m,48);
    }
    return out;
}
std::vector<std::array<float,12>> expected(const Case &c,const Frame &f,const Trs &space,double scale) {
    std::vector<Trs> world;
    std::vector<std::array<float,12>> out;
    for (int i=0;i<nodeCount;++i) {
        const auto &plan=plans[i];
        const auto &t=c.own[i],&s=c.from[i];
        const Trs above=plan.source<0 || parents[plan.source]<0?Trs{}:f.world[parents[plan.source]];
        auto local=t;
        if (plan.mode!=TargetNode::Rest) {
            const auto now=inverse(above)*f.world[plan.source];
            if (plan.mode==TargetNode::Same) local=now;
            else {
                const auto change=t.q*conj(s.q);
                local.q=change*now.q;
                if (plan.mode==TargetNode::Hips) local.p=t.p+(now.p-s.p)*plan.ratio;
                if (plan.mode==TargetNode::Free) local.p=t.p+turn(change,now.p-s.p)*(t.s/s.s);
            }
        }
        world.push_back((plan.parent<0?above:world[plan.parent])*local);
        out.push_back(narrow(rows(space*world.back()*c.skin[i]),scale));
    }
    return out;
}
double distance(std::span<const unsigned char> bytes,const std::vector<std::array<float,12>> &wanted,int from=0,int to=nodeCount) {
    double worst=0;
    for (int i=from;i<to;++i) for (int k=0;k<12;++k) {
        float x;
        std::memcpy(&x,bytes.data()+i*48+k*4,4);
        worst=std::max(worst,std::isfinite(x)?std::abs(double(x)-wanted[i][k]):1e9);
    }
    return worst;
}

template<class T> View table(const std::vector<T> &values) {
    View v{std::make_shared<Data>()};
    v.data->stride=16;
    v.data->bytes=std::make_shared<Bytes>(values.size()*sizeof(T));
    std::memcpy(v.data->bytes->data(),values.data(),v.data->bytes->size());
    return v;
}
View buffer(size_t n) {return table(std::vector<std::array<float,4>>(n));}
void put(View &v,size_t pos,auto value) {std::memcpy(v.write().data()+pos,&value,sizeof(value));}

int numbers() {
    const Case c;
    auto skeleton=rig::Retarget::load(table(c.sources),table(c.nodes),palette);
    CHECK(skeleton && skeleton->size()==nodeCount);
    auto mesh=rig::RetargetedMesh::load(skeleton,table(c.bones),palette);
    CHECK(mesh && mesh->bytes()==nodeCount*48);
    std::vector<unsigned char> out(mesh->bytes());
    uint64_t revision=0;
    for (const auto &space:{Trs{},lying}) for (double scale:{1.,.85}) for (double most:{0.,.3,2.}) {
        const Frame now(c,most),before(c,most);
        for (u32 side=0;side<2;++side) {
            const auto &frame=side?before:now;
            const auto bytes=lane(c,frame,space,scale);
            CHECK(mesh->write({bytes,float(scale),space.q.x!=0,0,side,++revision},out));
            CHECK(distance(out,expected(c,frame,space,scale))<2e-5);
        }
    }
    // At rest a changed skeleton shows its own rest pose, an unchanged one the game's matrices.
    {
        const Frame rest(c,0);
        const auto bytes=lane(c,rest,lying,1);
        CHECK(mesh->write({bytes,1,true,0,0,++revision},out));
        std::vector<std::array<float,12>> wanted;
        std::vector<Trs> world;
        for (int i=0;i<nodeCount;++i) {
            world.push_back(plans[i].parent<0?c.own[i]:world[plans[i].parent]*c.own[i]);
            wanted.push_back(narrow(rows(lying*world[i]*c.skin[i])));
        }
        CHECK(distance(out,wanted,0,8)<2e-5 && distance(out,wanted,9)<2e-5);
        // An equal revision names the same pose, whatever the caller passes.
        auto other=bytes;
        other[200]^=0x40;
        auto again=out;
        CHECK(mesh->write({other,1,true,0,0,revision},again) && again==out);
        CHECK(mesh->write({other,1,true,1,0,revision},again) && again!=out); // another character
        CHECK(!mesh->write({std::span(bytes).first(bytes.size()-4),1,true,2,0,++revision},again));
        other=bytes;
        const float broken=std::numeric_limits<float>::infinity();
        std::memcpy(other.data()+48,&broken,4);
        CHECK(!mesh->write({other,1,true,0,0,++revision},again));
        // Bones the mesh does not hang on may be missing.
        auto part=std::vector(c.bones.begin()+10,c.bones.end());
        auto tail=rig::RetargetedMesh::load(skeleton,table(part),palette);
        again.resize(tail->bytes());
        CHECK(tail->write({other,1,true,0,0,revision},again));
        const std::vector<bool> needs{true,false,false,false,false,false,true,true};
        CHECK(tail->needs==needs);
        // The game scales a part away. What hangs on it keeps to its rest pose instead of turning infinite.
        other=bytes;
        std::memset(other.data()+48,0,48);
        again.resize(mesh->bytes());
        CHECK(mesh->write({other,1,true,0,0,++revision},again));
    }
    auto reject=[&](auto change) {
        auto sources=c.sources;
        auto nodes=c.nodes;
        auto bones=c.bones;
        change(sources,nodes,bones);
        auto loaded=rig::Retarget::load(table(sources),table(nodes),palette);
        return !loaded || !rig::RetargetedMesh::load(loaded,table(bones),palette);
    };
    CHECK(!reject([](auto &,auto &,auto &){}));
    CHECK(reject([](auto &s,auto &,auto &){s[3].matrix=palette;}));
    CHECK(reject([](auto &s,auto &,auto &){s[3].parent=3;}));
    CHECK(reject([](auto &,auto &n,auto &){n[4].parent=9;}));
    CHECK(reject([](auto &,auto &n,auto &){n[2].source=-1;}));
    CHECK(reject([](auto &,auto &n,auto &){n[2].rotation[3]=3;}));
    CHECK(reject([](auto &,auto &n,auto &){n[2].mode=5;}));
    CHECK(reject([](auto &,auto &n,auto &){n[2].sourceScale=0;}));
    CHECK(reject([](auto &,auto &,auto &b){b[2].node=nodeCount;}));
    CHECK(reject([](auto &,auto &,auto &b){b.resize(257,b[0]);}));
    return 0;
}

void VKAPI_CALL unused(VkCommandBuffer,VkBuffer,VkDeviceSize,u32,u32) {}

int scripts() {
    using namespace ef::vk;
    const Case c;
    const fs::path dir="retarget-case/Mods";
    fs::create_directories(dir);
    auto save=[&](const char *name,const auto &values) {
        std::ofstream(dir/name,std::ios::binary).write(reinterpret_cast<const char *>(values.data()),
            std::streamsize(values.size()*sizeof(values[0])));
    };
    auto manifest=[&](bool enabled) {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,skeleton,pose-status"
            <<(enabled?",skeleton-retarget":"")<<"\nentry=model.ini\n";
    };
    save("sources.buf",c.sources);save("nodes.buf",c.nodes);save("bones.buf",c.bones);
    save("tail.buf",std::vector(c.bones.begin()+10,c.bones.end()));
    std::ofstream(dir/"model.efvk")<<R"(namespace=Test
[NativeSkeletonBody]
bones=8
instances=2
component=0,4,identity
component=4,4,identity
retarget=0,ResourceSources,ResourceNodes,ResourceBones
retarget=3,ResourceSources,ResourceNodes,ResourceTail
[ResourceSources]
type=StructuredBuffer
stride=16
filename=sources.buf
[ResourceNodes]
type=StructuredBuffer
stride=16
filename=nodes.buf
[ResourceBones]
type=StructuredBuffer
stride=16
filename=bones.buf
[ResourceTail]
type=StructuredBuffer
stride=16
filename=tail.buf
[CommandListDraw]
handling=skip
vs-t0=ref skeleton.palette
vs-cb2=ref skeleton.config
drawindexed=3,0,0
[TextureOverrideFirst]
hash=12345670
match_index_count=3
skeleton=NativeSkeletonBody,0,0,first_index,0,vs-cb2,vs-t0
skeleton.retarget=0
run=CommandListDraw
[TextureOverrideSecond]
hash=12345671
match_index_count=3
skeleton=NativeSkeletonBody,1,0,first_index,0,vs-cb2,vs-t0
skeleton.retarget=0
run=CommandListDraw
[TextureOverrideUnknown]
hash=12345672
match_index_count=3
skeleton=NativeSkeletonBody,0,0,first_index,0,vs-cb2,vs-t0
skeleton.retarget=1
run=CommandListDraw
[TextureOverrideInline]
hash=12345673
match_index_count=3
skeleton=NativeSkeletonBody,0,0,first_index,0,vs-cb3,constant
skeleton.retarget=0
run=CommandListDraw
)";
    Scripts vm;
    manifest(false);vm.load(dir);
    CHECK(vm.stats().fallbackPacks==1);
    manifest(true);vm.load(dir);
    CHECK(vm.stats().nativeEntries==1 && !vm.stats().invalid && vm.stats().features.skeletonRetarget);

    auto runtime=std::make_unique<Runtime>();
    rt=runtime.get();
    api.CmdDrawIndexedIndirect=unused;
    const auto cmd=reinterpret_cast<VkCommandBuffer>(11);
    Bytes memory(1024*1024);
    auto &page=rt->recordings[cmd].pages.emplace_back();
    page.buffer=reinterpret_cast<VkBuffer>(12);
    page.ptr=memory.data();page.capacity=memory.size();
    PoseGates pass;
    pass.begin(true);
    std::array<BatchDraw,1> batch{};
    batch[0].draw={3,0,0};batch[0].instances=1;

    auto config=buffer(16),stream=buffer(1700);
    struct Shown {Frame now,before;};
    bool lit=false;
    // Each component binds its own matrices, both lanes in one stream.
    auto call=[&](u32 kind,u32 slot,const Shown &f) {
        const auto one=lane(c,f.now,lying,1),two=lane(c,f.before,lying,1);
        const size_t from=kind==1?split*48:0;
        std::memcpy(stream.write().data()+1539*16,one.data()+from,split*48);
        std::memcpy(stream.write().data()+1603*16,two.data()+from,split*48);
        put(config,80,1536u);put(config,84,1600u);
        put(config,0,1.f);put(config,16+8,1.f);put(config,32+4,1.f); // Z of the mesh points up
        Input in{0x12345670+kind,3,slot};
        in.sharedPoseConfigs=lit?4:0;
        in.resolve=[&](std::string_view s){return s=="vs-t0"?stream:config;};
        return vm.execute(in);
    };
    auto view=[&](const Output &o,DrawSlots::Stage stage,u32 slot) {return o.draws.at(0).slots.get(stage,slot);};
    auto offset=[&](const Output &o,u32 side) {
        u32 x;
        std::memcpy(&x,view(o,DrawSlots::VertexConstants,2).read().data()+80+4*side,4);
        return x;
    };
    const std::array<Shown,2> actors{Shown{Frame(c,.4),Frame(c,.4)},Shown{Frame(c,.4),Frame(c,.4)}};
    auto matches=[&](std::span<const unsigned char> rows,const Output &o,const Shown &f) {
        return distance(rows.subspan((offset(o,0)+3)*16),expected(c,f.now,lying,1))<2e-5 &&
               distance(rows.subspan((offset(o,1)+3)*16),expected(c,f.before,lying,1))<2e-5;
    };

    // The first component of a frame is drawn before the second has delivered its matrices.
    auto early=call(0,0,actors[0]),other=call(0,1,actors[1]);
    CHECK(early.skip && early.draws.size()==1 && early.poses && early.poses->waits.size()==1);
    CHECK(offset(early,0)==1533 && offset(early,1)==1533+nodeCount*3);
    PoseUploads uploads(early.poses->waits),others(other.poses->waits);
    auto bound=uploads.bind(cmd,view(early,DrawSlots::VertexViews,0),0,true);
    auto second=others.bind(cmd,view(other,DrawSlots::VertexViews,0),0,true);
    CHECK(bound && bound->buffer && second && second->buffer && bound->offset!=second->offset);
    auto gate=uploads.arm(cmd,pass,{3,0,0,1},batch);
    CHECK(gate && others.arm(cmd,pass,{3,1,0,1},batch));
    auto instances=[&](u32 i) {
        u32 x;
        std::memcpy(&x,memory.data()+gate->offset+sizeof(VkDrawIndexedIndirectCommand)*i+4,4);
        return x;
    };
    CHECK(instances(0)==1 && !instances(1));
    auto last=call(1,0,actors[0]);
    CHECK(last.draws.size()==1 && last.poses && last.poses->waits.empty() && last.poses->arrivals.size()==1);
    pass.publish(*last.poses);
    CHECK(!instances(0) && instances(1)==1);
    const auto mapped=[&](Bound b) {return std::span<const unsigned char>(memory).subspan(b.offset);};
    CHECK(matches(mapped(*bound),early,actors[0]));
    CHECK(!matches(mapped(*second),other,actors[1]));
    pass.publish(*call(1,1,actors[1]).poses);
    CHECK(matches(mapped(*second),other,actors[1]) && matches(mapped(*bound),early,actors[0]));

    // Later passes share one finished palette.
    const auto ready=view(last,DrawSlots::VertexViews,0);
    CHECK(matches(ready.read(),last,actors[0]));
    const auto done=vm.stats().retargets;
    auto shadow=call(0,0,actors[0]);
    CHECK(!shadow.poses && view(shadow,DrawSlots::VertexViews,0).data==ready.data && vm.stats().retargets==done);

    // The next frame leaves the recorded one alone.
    vm.present();
    const std::array<Shown,1> next{Shown{Frame(c,.4),actors[0].now}};
    CHECK(call(0,0,next[0]).poses && call(1,0,next[0]).draws.size()==1);
    auto later=call(0,0,next[0]);
    CHECK(!later.poses && matches(view(later,DrawSlots::VertexViews,0).read(),later,next[0]));
    CHECK(matches(ready.read(),last,actors[0]));

    // A component that stays away keeps the original. So does a declaration that does not exist, or a draw
    // with its matrices in a constant buffer.
    vm.present();
    CHECK(call(0,0,next[0]).poses);
    vm.present();
    CHECK(!call(2,0,next[0]).skip && !call(3,0,next[0]).skip);

    // A pixel shader that reads three rows before each pose gets the game's own. The late matrices land behind them.
    vm.present();
    lit=true;
    put(config,76,16u);put(stream,1536*16,17.f);put(stream,1600*16,19.f);
    auto face=call(0,0,next[0]);
    CHECK(face.poses && face.poses->waits.size()==2 && offset(face,1)-offset(face,0)==nodeCount*3+3);
    PoseUploads shared(face.poses->waits);
    auto headed=shared.bind(cmd,view(face,DrawSlots::VertexViews,0),0,true);
    CHECK(headed && headed->buffer);
    gate=shared.arm(cmd,pass,{3,0,0,1},batch);
    CHECK(gate && instances(0)==1);
    auto supplier=call(1,0,next[0]);
    pass.publish(*supplier.poses);
    CHECK(!instances(0) && instances(1)==1 && matches(mapped(*headed),face,next[0]));
    CHECK(matches(view(supplier,DrawSlots::VertexViews,0).read(),supplier,next[0]));
    for (u32 side=0;side<2;++side) {
        float x;
        std::memcpy(&x,mapped(*headed).data()+offset(face,side)*16,4);
        CHECK(x==(side?19:17));
    }

    // Tables are checked before the package takes over.
    auto refused=[&] {vm.load(dir);return vm.stats().fallbackPacks==1 && !vm.stats().nativeEntries;};
    save("nodes.buf",std::vector<char>(79));
    CHECK(refused());
    fs::remove(dir/"nodes.buf");
    CHECK(refused());
    return 0;
}
}

int main() {
    if (const int line=numbers()) return line;
    return scripts();
}
