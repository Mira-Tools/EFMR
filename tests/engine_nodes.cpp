#include "game/node_pose.h"
#include "script/scripts.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
bool near(float a,float b) {return std::abs(a-b)<1e-5f;}

int leases() {
    using namespace nodes;
    const float r=std::sqrt(.5f);
    const Shift lift{{0,.1f,0}},turn{{0,0,0},{0,r,0,r}},none{};
    LocalPose engine{{1,2,3},{0,0,0,1}};
    Lease lease;
    auto step=[&](const Shift &shift) {
        const auto pose=lease.apply(engine,shift);
        if (pose) {engine=*pose;lease.wrote(engine);}
        return pose.has_value();
    };
    // A node the game leaves alone is written once.
    CHECK(step(lift) && near(engine.position.y,2.1f) && !step(lift) && !step(lift));
    // A new value starts from the original, not from the shifted pose.
    CHECK(step({{0,.2f,0}}) && near(engine.position.y,2.2f));
    // Animation writes the node in every frame.
    for (float y=5;y<8;++y) {
        engine={{0,y,0},{0,0,0,1}};
        CHECK(step(lift) && near(engine.position.y,y+.1f));
    }
    // The rotation is applied in front of the node's own, and normalized.
    engine={{1,0,0},{r,0,0,r}};
    CHECK(step(turn) && near(engine.position.x,1));
    const auto q=camera::normalize(turn.turn*Quat{r,0,0,r});
    CHECK(near(engine.rotation.x,q.x) && near(engine.rotation.y,q.y) && near(engine.rotation.z,q.z) && near(engine.rotation.w,q.w));
    // The end of a rule returns the original, unless the game wrote since.
    const auto back=lease.release(engine);
    CHECK(back && near(back->rotation.x,r) && near(back->rotation.y,0));
    CHECK(!lease.release({{9,9,9}}));
    // Neutral values restore once and then leave the node alone.
    CHECK(step(none) && near(engine.rotation.x,r) && !step(none) && !lease.release(engine));
    Lease idle;
    CHECK(!idle.apply(engine,none) && !idle.release(engine));
    return 0;
}

int scripts() {
    const auto mods=fs::absolute("node-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    Scripts vm;
    auto load=[&](std::string_view data,std::string_view features="engine-nodes,animation,animation-drivers") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=nodes.ini\n";
        std::ofstream(dir/"nodes.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    const std::string good="[NativeNodeA]\nmodel=chr_a\nanchor=Root/Hand\noffset=0,1,0\n";
    load(good,"animation");
    CHECK(vm.stats().fallbackPacks==1 && vm.engine().nodes.empty());
    for (const auto *bad:{"model=chr_a\noffset=0,1,0","anchor=Root\noffset=0,1,0","model=chr_a\nanchor=Root\nnode=Root\noffset=0,1,0",
             "model=chr_a\nanchor=Root","model=chr_a\nanchor=Root//Hand\noffset=0,1,0","model=chr_a\nanchor=/Root\noffset=0,1,0",
             "model=a/b\nanchor=Root\noffset=0,1,0","model=chr_a\nnode=Root\nchild=wpn\noffset=0,1,0","model=chr_a\nnode=Root\noffset=0,1",
             "model=chr_a\nnode=Root\nrotate=0,0,0","model=chr_a\nnode=Root\noffset=0,1,0\noffset=0,1,0","model=chr_a\nnode=Root\noffset=0,,0",
             "model=chr_a\nnode=Root\nscale=1,1,1\noffset=0,1,0"}) {
        load("[NativeNodeBad]\n"+std::string(bad));
        CHECK(vm.stats().fallbackPacks==1 && vm.engine().nodes.empty());
    }
    // The values follow menus, drivers and curves of the same frame.
    load(R"([Constants]
global $outfit=1
global persist $lift=0.05
global $spin=0
[NativeAnimationSway]
duration=2
phase=$phase
value=$sway
range=0,0.1
[NativeCurveTilt]
source=$phase
target=$tilt
samples=0,1
[NativeNodeWeapon]
model=chr_0000_Example
anchor=Root/PropBone_Root/PropBone_01
child=wpn_Example
offset=$sway, $lift*2, 0
rotate=0, $tilt, 0, 1
active=$outfit==1
[NativeNodeRoot]
model=chr_0000_Example
node=Root/Bip001
offset=0,$lift*100,0
[Present]
$lift=$lift
)");
    const auto &e=vm.engine();
    CHECK(!vm.stats().fallbackPacks && !vm.stats().unprovided && e.nodes.size()==2);
    CHECK(e.nodes[0].prop && e.nodes[0].model=="chr_0000_Example" && e.nodes[0].path=="Root/PropBone_Root/PropBone_01" &&
          e.nodes[0].child=="wpn_Example" && e.nodes[0].section=="nativenodeweapon" && !e.nodes[1].prop);
    CHECK(!e.nodeValues[0].active && !e.nodeRevision);
    vm.present(Frame{1});
    CHECK(e.nodeRevision==1 && e.nodeValues[0].active && near(e.nodeValues[0].offset[1],.1f) && !e.nodeValues[0].offset[0]);
    // A root further than its limit stops at 0.2 m.
    CHECK(e.nodeValues[1].active && near(e.nodeValues[1].offset[1],.2f));
    vm.present(Frame{2});
    const float r=std::sqrt(1.25f);
    CHECK(e.nodeRevision==2 && near(e.nodeValues[0].offset[0],.05f) &&
          near(e.nodeValues[0].rotation[1],.5f/r) && near(e.nodeValues[0].rotation[3],1/r));
    // The same values are not published twice.
    vm.present(Frame{2});
    CHECK(e.nodeRevision==2);

    // Values that are no pose leave the node to the game.
    load("[Constants]\nglobal $zero=0\nglobal $on=1\n[NativeNodeA]\nmodel=chr_a\nnode=Root\nrotate=$zero,0,0,0\n"
         "[NativeNodeB]\nmodel=chr_a\nnode=Root/B\noffset=1/$zero,0,0\n[NativeNodeC]\nmodel=chr_a\nnode=Root/C\noffset=0,0.1,0\nactive=$on\n"
         "[Present]\n$on=time<3\n");
    vm.present(Frame{1});
    const auto &now=vm.engine();
    CHECK(!now.nodeValues[0].active && !now.nodeValues[1].active && now.nodeValues[2].active);
    vm.present(Frame{4});
    CHECK(!now.nodeValues[2].active && now.nodeValues[2]==EngineNodeValue{});
    std::error_code ec;
    fs::remove_all(mods.parent_path(),ec);
    return 0;
}
}

int main() {
    if (const int line=leases()) return line;
    return scripts();
}
