#include "script/scripts.h"
#include "script/transition.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
using script::Sweep;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
bool near(float a,float b) {return std::abs(a-b)<1e-4f;}

int sweeps() {
    Sweep s;
    const auto step=[&](float value,double time,float duration=1,bool enabled=true) {s.update(std::array{value},time,duration,enabled);};
    // The values of a file that just loaded are no change.
    step(1,10);
    step(1,10.1);
    CHECK(!s.running());
    step(2,10.2);
    CHECK(s.running() && near(s.front(),0) && !s.returning() && s.leaving()[0]==1 && s.started()==1);
    step(2,10.6);
    CHECK(near(s.front(),.4f));
    // A third outfit takes over the new side. The old one keeps leaving,
    // and nothing starts over.
    step(3,10.7);
    CHECK(near(s.front(),.5f) && s.leaving()[0]==1 && s.started()==1);
    // Back to the one that leaves: the same front runs the other way.
    step(1,10.8);
    CHECK(s.running() && s.returning() && near(s.front(),.6f) && s.leaving()[0]==3);
    step(1,11.1);
    CHECK(near(s.front(),.3f));
    // And forward again.
    step(3,11.1);
    CHECK(!s.returning() && s.leaving()[0]==1);
    step(3,11.7);
    CHECK(near(s.front(),.9f));
    step(3,11.9);
    CHECK(!s.running() && s.front()==0);
    step(3,20);
    CHECK(!s.running() && s.started()==1);
    // Frames that took long end it, they never leave it behind.
    step(4,20.1);
    step(4,90);
    CHECK(!s.running());
    // Too short or too long durations are limited.
    step(5,90,.001f);
    step(5,90.04,.001f);
    CHECK(s.running());
    step(5,90.06,.001f);
    CHECK(!s.running());
    step(6,91,100);
    step(6,92.9,100);
    CHECK(s.running());
    step(6,93.1,100);
    CHECK(!s.running());
    // Switched off, a change shows at once, also in the middle of one.
    step(7,94,1,false);
    CHECK(!s.running());
    step(8,95);
    step(8,95.5,1,false);
    CHECK(!s.running());
    step(8,95.6);
    CHECK(!s.running());
    // However fast someone switches, one duration after the last change
    // nothing is left.
    double time=100;
    for (int i=0;i<200;++i) step(float(i%5),time+=.013);
    for (int i=0;i<80;++i) step(4,time+=.013);
    CHECK(!s.running());
    return 0;
}

struct Case {
    std::filesystem::path mods=std::filesystem::absolute("transition-case/Mods"),dir=mods/"Local";
    Scripts vm;
    float time=1;
    Case() {std::filesystem::create_directories(dir);}
    void load(std::string_view data,std::string_view features="dissolve,uv-transform") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=look.ini\n";
        std::ofstream(dir/"look.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    }
    void present(float seconds,u32 outfit=0,u32 hat=0) {vm.present({.time=time+=seconds,.width=outfit,.height=hat});}
    Output draw(u32 outputs=3) {
        Input in{0x11223344,6};
        in.outputs=outputs;in.pixelViews=8;in.materials={0,1,2};
        return vm.execute(in);
    }
};
constexpr auto parts=R"(
[Constants]
global persist $outfit=0
global $hat=0
global $changing
global $front
global $want=1
[Present]
; The size of the window stands for a key or a menu here.
$outfit=window_width
$hat=window_height
[NativeTransitionLook]
watch=$outfit,$hat
duration=1
from=0,0,2
to=0,0,0
edge=0.1
light=4,2,1
enabled=$want
active=$changing
progress=$front
[TextureOverrideA]
hash=11223344
match_index_count=6
handling=skip
material.uv=2,2,0,0
transition=NativeTransitionLook,CommandListParts
material.uv=null
drawindexed=6,600,0
[CommandListParts]
if $outfit==0
drawindexed=6,0,0
elif $outfit==1
drawindexed=6,100,0
else
drawindexed=6,200,0
endif
if $hat
drawindexed=6,300,0
endif
)";

int scripts() {
    Case c;
    auto &vm=c.vm;
    c.load(parts,"uv-transform");
    CHECK(vm.stats().fallbackPacks==1);
    const std::string section="[NativeTransitionA]\nwatch=$a\nduration=1\nfrom=0,0,1\nto=0,0,0\n";
    const std::string use="[TextureOverrideA]\nhash=11223344\nmatch_index_count=6\n";
    for (const auto &bad:std::vector<std::string>{"[NativeTransitionA]\nduration=1\nfrom=0,0,1\nto=0,0,0\n","[NativeTransitionA]\nwatch=$a\nfrom=0,0,1\nto=0,0,0\n",
             "[NativeTransitionA]\nwatch=$a\nduration=1\nfrom=0,0,1\n",section+"from=0,0,2\n",section+"colour=1,1,1\n",section+"light=1,1,1\n",
             section+"active=$x+1\n",section+section,
             use+"transition=NativeTransitionA,CommandListB\n[CommandListB]\ndrawindexed=3,0,0\n",section+use+"transition=NativeTransitionA\n",
             section+use+"transition=NativeTransitionA,CustomShaderB\n",section+"[Present]\ntransition=NativeTransitionA,CommandListB\n",
             use+"material.dissolve=0.5\n",use+"material.dissolve=0.5,0,0,1,0,0\n",use+"material.dissolve=0.5,0,0,1,0,0,0,1,1\n"}) {
        c.load(bad);
        CHECK(vm.stats().fallbackPacks==1);
    }
    c.load(parts);
    CHECK(!vm.stats().fallbackPacks && vm.stats().features.dissolve && vm.transitions().declared==1);
    CHECK(!vm.stats().unprovided);
    c.present(.1f);
    c.present(.1f);
    auto out=c.draw();
    CHECK(!out.failed && out.draws.size()==2 && out.draws[0].draw.first==0);
    // At rest a draw only names the programs that it may need soon, and a
    // draw outside of the transition not even those.
    CHECK(out.draws[0].edits && !out.draws[0].edits->dissolve && out.draws[0].upcoming && out.draws[0].upcoming->dissolve &&
          out.draws[0].upcoming->moved==1 && !out.draws[1].upcoming && !out.draws[1].edits);

    c.present(.1f,1,1);
    CHECK(vm.transitions().running==1);
    c.present(.25f,1,1);
    CHECK(near(vm.value("$\\demo\\front"),.25f) && vm.value("$\\demo\\changing")==1);
    // The parts that leave come first, with the values they had. Every pass
    // of the mesh is cut by the same plane, each layer on its own side.
    for (const u32 outputs:{3u,31u,1u,0u}) {
        out=c.draw(outputs);
        CHECK(!out.failed && out.skip && out.draws.size()==4);
        const auto &d=out.draws;
        CHECK(d[0].draw.first==0 && d[1].draw.first==100 && d[2].draw.first==300 && d[3].draw.first==600);
        CHECK(d[0].edits->leaving && !d[1].edits->leaving && d[1].edits->rows==d[2].edits->rows && !d[3].edits && !d[0].upcoming);
        for (const auto k:{0,1,2}) CHECK(d[k].edits->dissolve && d[k].edits->edge && d[k].edits->moved==1 && d[k].edits->rows[0][0]==2);
        const auto &old=d[0].edits->rows[DrawEdits::Plane],&now=d[1].edits->rows[DrawEdits::Plane];
        for (int k=0;k<4;++k) CHECK(old[k]==-now[k]);
        // A quarter of the way from 2 down to 0, with the margins.
        CHECK(near(old[2],-1) && near(old[3],-2.1f+.25f*2.2f));
        CHECK(d[0].edits->rows[DrawEdits::Edge]==std::array<float,4>({4,2,1,.1f}));
    }
    // The values belong to the frame again, also for the user's settings.
    CHECK(vm.value("$\\demo\\outfit")==1 && vm.value("$\\demo\\hat")==1);
    c.present(.1f,2,1);
    out=c.draw();
    CHECK(out.draws.size()==4 && out.draws[0].draw.first==0 && out.draws[1].draw.first==200 && near(vm.value("$\\demo\\front"),.35f));
    c.present(.1f,0,0);
    out=c.draw();
    // Back: what leaves now is the outfit that had arrived.
    CHECK(out.draws.size()==4 && out.draws[0].draw.first==200 && out.draws[1].draw.first==300 && out.draws[2].draw.first==0);
    CHECK(out.draws[2].edits->rows[DrawEdits::Plane][2]==-1 && out.draws[0].edits->leaving && !out.draws[2].edits->leaving);
    c.present(.5f);
    CHECK(!vm.transitions().running && !vm.value("$\\demo\\changing") && !vm.value("$\\demo\\front"));
    out=c.draw();
    CHECK(out.draws.size()==2 && out.draws[0].draw.first==0 && !out.draws[0].edits->dissolve && out.draws[0].upcoming);
    // A reload in the middle starts without anything on its way.
    c.present(.1f,1);
    c.present(.1f,1);
    CHECK(vm.transitions().running==1);
    c.load(parts);
    CHECK(!vm.transitions().running && c.draw().draws.size()==2);
    c.present(.1f,1);
    c.present(.1f,1);
    CHECK(!vm.transitions().running && c.draw().draws[0].draw.first==100);

    // A fault while the old values are in place leaves the frame's own.
    auto broken=std::string(parts);
    broken.replace(broken.find("drawindexed=6,0,0"),17,"drawindexed=6,0,1/0");
    c.load(broken);
    c.present(.1f);
    c.present(.1f,1);
    c.present(.1f,1);
    out=c.draw();
    CHECK(out.failed && out.draws.empty() && !out.skip && vm.value("$\\demo\\outfit")==1);
    // An abort in one layer does not take the other with it.
    broken=std::string(parts);
    broken.replace(broken.find("drawindexed=6,0,0"),17,"drawindexed=6,0,0\nhandling=abort");
    c.load(broken);
    c.present(.1f);
    c.present(.1f,1,1);
    c.present(.1f,1,1);
    out=c.draw();
    CHECK(!out.failed && out.draws.size()==4);
    return 0;
}

int dissolves() {
    Case c;
    auto &vm=c.vm;
    c.load(R"([Constants]
global $p=0
[TextureOverrideA]
hash=11223344
match_index_count=6
handling=skip
$p=first_instance/4
material.dissolve=$p,0,0,2,0,0,0,0.1,4,2,1
drawindexed=6,0,0
material.dissolve=$p,1,0,0,3,0,0
drawindexed=6,0,0
material.dissolve=null
drawindexed=6,0,0
)");
    CHECK(!vm.stats().fallbackPacks);
    c.present(.1f);
    Input in{0x11223344,6};
    in.outputs=3;
    auto out=vm.execute(in);
    CHECK(out.draws.size()==3 && !out.draws[0].edits && !out.draws[1].edits && !out.draws[2].edits);
    in.start=2;
    out=vm.execute(in);
    CHECK(out.draws.size()==3 && out.draws[0].edits && out.draws[1].edits && !out.draws[2].edits);
    const auto &lit=*out.draws[0].edits,&dark=*out.draws[1].edits;
    // Half of the way from 2 down to 0, with the margin for the light.
    CHECK(lit.dissolve && lit.edge && !lit.leaving && near(lit.rows[DrawEdits::Plane][2],-1) && near(lit.rows[DrawEdits::Plane][3],-1));
    CHECK(dark.dissolve && !dark.edge && near(dark.rows[DrawEdits::Plane][0],1) && near(dark.rows[DrawEdits::Plane][3],2));
    in.start=4;
    out=vm.execute(in);
    CHECK(near(out.draws[0].edits->rows[DrawEdits::Plane][3],.1f) && near(out.draws[1].edits->rows[DrawEdits::Plane][3],3));
    return 0;
}
}

int main() {
    for (const auto test:{sweeps,scripts,dissolves}) if (const auto line=test()) return line;
    std::cout<<"Transitions: sweeps, scripts and dissolves\n";
    return 0;
}
