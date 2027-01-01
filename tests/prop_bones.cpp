#include "script/scripts.h"
#include "rig/pose_links.h"
#include "rig/prop.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
using namespace ef;
using rig::PropTrack;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)){std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}}while(0)
namespace {
using camera::Vec3;
using camera::Quat;
using Rows=std::array<float,12>;
View buffer(size_t rows) {
    View v{std::make_shared<Data>()};
    v.data->stride=16;v.data->bytes=std::make_shared<Bytes>(rows*16);
    return v;
}
void put(View &v,size_t pos,auto num) {std::memcpy(v.write().data()+pos,&num,sizeof(num));}
// The matrix of a bone, three rows of four, from a row on.
Rows rows(const View &v,size_t row) {
    Rows m;
    std::memcpy(&m,v.read().data()+row*16,sizeof(m));
    return m;
}
Rows matrix(Vec3 p,Quat q) {
    const auto x=rotate(q,{1,0,0}),y=rotate(q,{0,1,0}),z=rotate(q,{0,0,1});
    return {x.x,y.x,z.x,p.x, x.y,y.y,z.y,p.y, x.z,y.z,z.z,p.z};
}
Vec3 apply(const Rows &m,Vec3 v) {
    return {m[0]*v.x+m[1]*v.y+m[2]*v.z+m[3],m[4]*v.x+m[5]*v.y+m[6]*v.z+m[7],m[8]*v.x+m[9]*v.y+m[10]*v.z+m[11]};
}
bool same(Vec3 a,Vec3 b,float e=1e-4f) {const auto d=a-b;return dot(d,d)<e*e;}
}

int main() {
    const Quat none{0,0,0,1},quarter=camera::axis_angle({0,1,0},90);
    // Two hands. The right one holds the prop until second 2.
    PropTrack track;
    track.grips={{0,1,{1,0,0},quarter},{2,3,{-1,0,0},none}};
    track.keys={{0,{0,0,0},none},{1,{0,2,0},none},{1.9,{0,2,0},none},{2,{5,0,0},none},{4,{7,0,0},quarter}};
    CHECK(track.settle() && track.grips[0].end==3 && track.grips[1].first==3 && track.grips[1].end==5);
    const auto spot=[&](double t) {return apply(track.at(t).matrix,{0,0,0});};
    CHECK(track.at(-1).bone==1 && same(spot(-1),{1,0,0}) && same(spot(.5),{1,1,0}) && same(spot(1),{1,2,0}));
    // Up to the change the prop rests on the last key of the old hand. It
    // never moves between the hands.
    CHECK(track.at(1.999).bone==1 && same(spot(1.999),{1,2,0}));
    CHECK(track.at(2).bone==3 && same(spot(2),{4,0,0}) && same(spot(3),{5,0,0}) && same(spot(9),{6,0,0}));
    // Turns blend too, and the grip's own bind pose comes first.
    const auto half=apply(track.at(3).matrix,{0,0,1});
    CHECK(same(half,Vec3{5,0,0}+rotate(camera::axis_angle({0,1,0},45),{0,0,1})));
    CHECK(same(apply(track.at(0).matrix,{0,0,1}),Vec3{1,0,0}+rotate(quarter,{0,0,1})));
    CHECK(same(apply(track.at(1,.5f).matrix,{0,0,0}),{1,1,0}));
    for (auto bad:{PropTrack{},PropTrack{track.grips,{}},PropTrack{{{0,1},{0,2}},track.keys},PropTrack{{{0,1},{9,2}},track.keys},
                   PropTrack{{{0,1}},{{1},{0}}}}) CHECK(!bad.settle());

    // The rows follow the hand of each lane, also across a change.
    {
        const auto hand=matrix({3,4,5},camera::axis_angle({1,0,0},30)),before=matrix({3,4,4},camera::axis_angle({1,0,0},20));
        const auto other=matrix({-3,1,0},camera::axis_angle({0,0,1},50));
        std::vector<unsigned char> palette(2*6*48);
        const auto set=[&](size_t bone,bool history,const Rows &m) {std::memcpy(palette.data()+((history?6:0)+bone)*48,&m,48);};
        const auto got=[&](bool history) {Rows m;std::memcpy(&m,palette.data()+((history?6:0)+5)*48,48);return m;};
        set(3,false,hand);set(3,true,before);set(1,false,other);set(1,true,other);
        const rig::PropBone prop{5,track.at(2.01),track.at(1.99)};
        rig::Component left{1,1},right{2,3};
        CHECK(rig::pose_props({&prop,1},right,palette,0,18,3)==6*48);
        CHECK(same(apply(got(false),{0,0,0}),apply(hand,spot(2.01))) && same(apply(got(true),{0,0,0}),{0,0,0}));
        CHECK(rig::pose_props({&prop,1},left,palette,0,18,3)==12*48);
        CHECK(same(apply(got(false),{0,0,0}),apply(hand,spot(2.01))) && same(apply(got(true),{0,0,0}),apply(other,spot(1.99))));
        CHECK(rig::pose_props({&prop,1},rig::Component{4,1},palette,0,18,3)==0);
    }

    // In a script: bones 0 and 1 are the hands, bone 2 carries the prop.
    auto dir=fs::path("prop-bones/Mods");
    fs::create_directories(dir);
    const float keys[]{0,0,0,0,0,0,0,1, 1,0,1,0,0,0,0,1, 2,0,0,2,0,0,0,1, 3,0,0,4,0,0,0,1};
    std::ofstream(dir/"fan.buf",std::ios::binary).write(reinterpret_cast<const char *>(keys),sizeof(keys));
    const std::string head="namespace=Demo\n[NativeSkeletonModel]\nbones=3\ninstances=2\ncomponent=0,1,identity\ncomponent=1,1,identity\nprop=2,NativePropFan\n",
        fan="[NativePropFan]\ntime=$seconds\ntrack=ResourceFan\nparent.0=0,0\nparent.1=2,1,10,0,0,0,0,0,1\n",
        resource="[ResourceFan]\ntype=Buffer\nstride=32\nfilename=fan.buf\n",
        draws=R"([Constants]
global $seconds=0
[TextureOverrideLeft]
hash=1234aaaa
match_index_count=3
handling=skip
skeleton=NativeSkeletonModel,0,0,1,0,vs-cb2,vs-t0
vs-t0=ref skeleton.palette
draw=from_caller
[TextureOverrideRight]
hash=1234bbbb
match_index_count=3
handling=skip
skeleton=NativeSkeletonModel,1,0,1,0,vs-cb2,vs-t0
vs-t0=ref skeleton.palette
draw=from_caller
[TextureOverrideLate]
hash=1234cccc
match_index_count=3
handling=skip
skeleton=NativeSkeletonModel,0,0,1,0,vs-cb2,vs-t0
skeleton.require=1
vs-t0=ref skeleton.palette
draw=from_caller
[KeyTime]
key=1
type=cycle
$seconds=1,2.5
)";
    Scripts vm;
    const auto load=[&](const std::string &text,bool allowed=true) {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,skeleton,pose-dependencies"<<(allowed?",native-prop":"")<<"\nentry=actor.ini\n";
        std::ofstream(dir/"actor.efvk")<<text;
        vm.load(dir);
        return vm.stats().nativeEntries==1 && !vm.stats().fallbackPacks;
    };
    CHECK(!load(head+fan+resource+draws,false));
    for (const auto &[from,to]:std::initializer_list<std::pair<std::string,std::string>>{
             {"prop=2,","prop=1,"},{"prop=2,","prop=3,"},{"prop=2,NativePropFan","prop=2,NativePropOther"},{"parent.1=2,1","parent.1=2,2"},
             {"parent.1=2","parent.1=0"},{"parent.1","parent.2"},{"time=$seconds\n",""},{"0,0,0,1\n","0,0,0\n"},{"0,0,0,1\n","0,0,0,0\n"},
             {"stride=32","stride=16"},{"fan.buf","none.buf"}}) {
        auto text=head+fan+resource+draws;
        text.replace(text.find(from),from.size(),to);
        CHECK(!load(text));
    }
    CHECK(load(head+fan+resource+draws));
    auto cfg=buffer(16),palette=buffer(1600);
    put(cfg,80,1536u);put(cfg,84,1552u);
    // One source bone per component: the hand now, and in the last frame.
    const auto now=matrix({1,2,3},camera::axis_angle({0,1,0},40)),old=matrix({1,2,2},camera::axis_angle({0,1,0},30));
    put(palette,1539*16,now);put(palette,1555*16,old);
    Input i{0x1234aaaa,3};
    i.resolve=[&](std::string_view key){return key=="vs-t0"?palette:key=="vs-cb2"?cfg:View{};};
    const auto draw=[&](u32 hash,Rows &current,Rows &history) {
        i.hash=hash;
        auto o=vm.execute(i);
        if (o.draws.size()!=1 || o.failed) return false;
        const auto &v=o.draws[0].slots.get(DrawSlots::VertexViews,0);
        // Slot 1 of a layout of three bones: 1536 + 2*9 rows, then its history.
        current=rows(v,1536+18+6);
        history=rows(v,1536+18+9+6);
        // Readers trust that nothing follows the written part.
        return v.data->zeroFrom>=size_t(1536+18+9+9)*16;
    };
    Rows current{},history{};
    vm.present(Frame{1});
    CHECK(draw(0x1234aaaa,current,history));
    CHECK(same(apply(current,{0,0,0}),apply(now,{0,0,0})) && same(apply(history,{0,0,0}),apply(old,{0,0,0})));
    const auto press=[&](float t) {
        Frame f{t};
        f.pressed=[](std::string_view key) {return key=="1";};
        vm.present(f);
    };
    press(2);
    CHECK(vm.value("$\\demo\\seconds")==1 && draw(0x1234aaaa,current,history));
    CHECK(same(apply(current,{0,0,0}),apply(now,{0,1,0})) && same(apply(history,{0,0,0}),apply(old,{0,0,0})));
    vm.present(Frame{3});
    CHECK(draw(0x1234aaaa,current,history) && same(apply(history,{0,0,0}),apply(old,{0,1,0})));
    // The change of hands: this frame hangs on the second hand, the history
    // still on the first.
    press(4);
    CHECK(vm.value("$\\demo\\seconds")==2.5f && draw(0x1234aaaa,current,history));
    CHECK(same(apply(history,{0,0,0}),apply(old,{0,1,0})));
    CHECK(draw(0x1234bbbb,current,history));
    CHECK(same(apply(current,{0,0,0}),apply(now,{10,0,3})) && same(apply(history,{0,0,0}),apply(old,{0,1,0})));
    vm.present(Frame{5});
    CHECK(draw(0x1234bbbb,current,history) && same(apply(history,{0,0,0}),apply(old,{10,0,3})));
    // The hand can arrive after the draw. Its rows and those of the prop
    // reach the draw together.
    vm.present(Frame{6});
    i.hash=0x1234cccc;
    const auto late=vm.execute(i);
    CHECK(!late.failed && late.draws.size()==1 && late.poses && late.poses->waits.size()==2);
    const auto &hand=late.poses->waits[0],&prop=late.poses->waits[1];
    CHECK(hand.source==size_t(1536+18+3)*16 && hand.bytes==48 && hand.missing==3);
    CHECK(prop.ticket==hand.ticket && prop.target==hand.target && prop.source==size_t(1536+18+6)*16 &&
          prop.destination==prop.source && prop.span==hand.span && prop.bytes==48 && prop.missing==3);
    i.hash=0x1234bbbb;
    const auto arrived=vm.execute(i);
    CHECK(arrived.poses && arrived.poses->arrivals.size()==1 && arrived.poses->arrivals[0].ticket==hand.ticket);
    CHECK(same(apply(rows(arrived.poses->arrivals[0].palette,1536+18+6),{0,0,0}),apply(now,{10,0,3})));
    CHECK(!vm.stats().errors);
    std::cout<<"prop bone checks passed\n";
}
