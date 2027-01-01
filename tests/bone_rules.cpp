#include "motion/bone_rules.h"
#include "script/scripts.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

using namespace ef;
using namespace ef::motion;
using namespace ef::camera;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
bool near(float a,float b,float e=1e-2f) {return std::abs(a-b)<e;}
bool near(Quat a,Quat b) {return std::abs(dot(a,b))>1-1e-6f;}
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
BoneRule rule(std::string source,std::string target,float factor=1) {
    BoneRule r;
    r.source=std::move(source);
    r.target=std::move(target);
    r.curve={{-180,-180*factor},{180,180*factor}};
    return r;
}

int measures() {
    const auto bind=euler(20,-35,70);
    const Vec3 along{1,0,0};
    auto r=rule("a","b");
    // A turn about the axis counts whole, in both directions, whatever the
    // bind pose is.
    for (const float a:{-170.f,-45.f,0.f,30.f,179.f}) CHECK(near(measured(r,bind,bind*axis_angle({1,0,0},a),along),a));
    // The sign of a stored quaternion does not matter.
    const auto q=bind*axis_angle({1,0,0},60);
    CHECK(near(measured(r,bind,{-q.x,-q.y,-q.z,-q.w},along),60));
    // A tilt of the bone is no twist, and a twist is no tilt.
    CHECK(near(measured(r,bind,bind*axis_angle({0,0,1},80),along),0));
    r.measure=BoneRule::Swing;
    r.axis={0,0,1};
    for (const float a:{-120.f,-10.f,0.f,90.f,150.f}) {
        CHECK(near(measured(r,bind,bind*axis_angle({0,0,1},a),along),a,.05f));
        // The turn about the bone's length comes first and changes nothing.
        CHECK(near(measured(r,bind,bind*axis_angle({0,0,1},a)*axis_angle(along,130),along),a,.05f));
    }
    CHECK(near(measured(r,bind,bind*axis_angle({0,1,0},80),along),0));

    r.curve={{-30,10},{0,0},{90,45},{120,45}};
    CHECK(near(r.added(-90),10) && near(r.added(-30),10) && near(r.added(-15),5) && near(r.added(30),15) && near(r.added(180),45));
    r.curve={{15,7}};
    CHECK(near(r.added(-5),7) && near(r.added(50),7));
    r.curve.clear();
    CHECK(r.added(50)==0);
    return 0;
}

int orders() {
    using Bones=std::vector<std::array<std::string,2>>;
    const auto order=[](const Bones &b) {return order_rules(b).order;};
    // Independent rules keep their order.
    CHECK((order({{"a","x"},{"b","y"},{"c","x"}})==std::vector<size_t>{0,1,2}));
    // A chain given backwards runs from its start, and both rules that turn a
    // bone come before the one that reads it.
    CHECK((order({{"c","d"},{"b","c"},{"a","b"},{"z","c"}})==std::vector<size_t>{2,1,3,0}));
    // A circle and a rule that turns what it reads are left out. What hangs
    // on them still runs.
    const auto looped=order_rules(Bones{{"a","b"},{"b","c"},{"c","a"},{"c","d"},{"e","e"},{"x","a"}});
    CHECK((looped.looped==std::vector<size_t>{0,1,2,4}) && (looped.order==std::vector<size_t>{3,5}));
    CHECK(order_rules({}).order.empty());
    return 0;
}

// An engine of a few transforms.
struct World {
    std::map<void *,Transform> local;
    unsigned reads{},writes{};
    RuleRig::Ops ops() {
        return {[this](void *b) {++reads;return local.at(b);},[this](void *b,const Transform &t) {++writes;local.at(b)=t;}};
    }
};
int rigs() {
    std::vector<GameBone> bind{{"Root"},{"Bip001_L_UpperArm",0,{1,0,0},euler(10,20,30)},{"Bip001_L_Forearm",1,{1.3f,0,0},euler(40,0,0)},
        {"Twist",1,{1.1f,0,0}},{"Pad",0,{1,.1f,0},euler(0,45,0)},{"Strap",4,{1,.2f,0}}};
    int objects[6];
    std::vector<void *> bones;
    for (auto &o:objects) bones.push_back(&o);
    World w;
    for (size_t i=0;i<bind.size();++i) {
        const auto &b=bind[i];
        const auto &p=bind[size_t(std::max(b.parent,0))];
        w.local[bones[i]]=b.parent<0?Transform{b.position,b.rotation}:
            Transform{rotate(inverse(p.rotation),b.position-p.position),normalize(inverse(p.rotation)*b.rotation)};
    }
    const auto start=w.local;
    auto lift=rule("bip001 l upperarm","PAD",.5f);
    lift.measure=BoneRule::Swing;
    lift.axis={0,0,1};
    lift.turn={0,0,1};
    auto strap=rule("Pad","Strap",2);
    strap.axis=strap.turn={0,0,1};
    RuleRig rig;
    std::string why;
    // The length of the arm leads to the forearm, not to the twist bone.
    CHECK(rig.add(0,lift,bind,bones,why) && rig.add(1,strap,bind,bones,why) && rig.size()==2);
    auto bad=lift;
    bad.target="Nothing";
    CHECK(!rig.add(2,bad,bind,bones,why) && why=="no bone Nothing");
    bad=lift;
    bad.source="Strap";
    CHECK(!rig.add(2,bad,bind,bones,why) && why.find("along")!=why.npos);
    bad.along={0,0,1};
    CHECK(!rig.add(2,bad,bind,bones,why) && why.find("length")!=why.npos);

    std::vector<RuleRig::Value> values{{1,false},{1,false}};
    const auto ops=w.ops();
    CHECK(rig.idle(values));
    values[0].active=true;
    CHECK(!rig.idle(values));
    // In the bind pose nothing is added and nothing is written.
    rig.run(values,ops);
    CHECK(!w.writes);
    auto *arm=bones[1],*pad=bones[4],*band=bones[5];
    const auto along=rotate(inverse(bind[1].rotation),Vec3{1,0,0});
    // A direction across the arm to swing about. The arm is not on an axis.
    auto across=lift;
    across.axis=camera::cross(along,{0,0,1});
    across.axis=across.axis*(1/std::sqrt(dot(across.axis,across.axis)));
    RuleRig exact;
    CHECK(exact.add(0,across,bind,bones,why) && exact.add(1,strap,bind,bones,why));
    w.local[arm].rotation=normalize(start.at(arm).rotation*axis_angle(across.axis,60));
    exact.run(values,ops);
    CHECK(near(w.local[pad].rotation,start.at(pad).rotation*axis_angle({0,0,1},30)) && near(w.local[band].rotation,start.at(band).rotation));
    // The second rule reads what the first one did in the same frame.
    values[1].active=true;
    exact.run(values,ops);
    CHECK(near(w.local[band].rotation,start.at(band).rotation*axis_angle({0,0,1},60)));
    const auto before=w.writes;
    exact.run(values,ops);
    CHECK(w.writes==before);
    // Less strength starts from the game's pose again.
    values[0].strength=.5f;
    exact.run(values,ops);
    CHECK(near(w.local[pad].rotation,start.at(pad).rotation*axis_angle({0,0,1},15)));
    // A bone that the game animates keeps its motion below the rule.
    const auto moved=normalize(euler(5,6,7));
    w.local[pad].rotation=moved;
    exact.run(values,ops);
    CHECK(near(w.local[pad].rotation,moved*axis_angle({0,0,1},15)));
    w.local[pad].rotation=start.at(pad).rotation;
    exact.run(values,ops);

    // Poses of another module are changed in its buffer. The engine is asked
    // only for the rest.
    std::vector<void *> own{arm,pad};
    std::vector<Transform> poses{{{},normalize(start.at(arm).rotation*axis_angle(across.axis,-40))},{{},moved}};
    exact.release(ops);
    const auto engine=w.local;
    values[0].strength=1;
    exact.run(values,ops,own,poses);
    CHECK(near(poses[1].rotation,moved*axis_angle({0,0,1},-20)) && near(w.local[pad].rotation,engine.at(pad).rotation));
    CHECK(near(w.local[arm].rotation,engine.at(arm).rotation) && !near(w.local[band].rotation,engine.at(band).rotation));

    // The end hands everything back, unless the game wrote since.
    values={{1,false},{1,false}};
    CHECK(!exact.idle(values));
    exact.run(values,ops);
    CHECK(exact.idle(values) && near(w.local[band].rotation,start.at(band).rotation));
    values={{1,true},{1,true}};
    exact.run(values,ops);
    w.local[band].rotation=moved;
    exact.release(ops);
    CHECK(near(w.local[band].rotation,moved) && near(w.local[pad].rotation,start.at(pad).rotation));
    return 0;
}

int scripts() {
    const auto mods=fs::absolute("bone-rule-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    Scripts vm;
    const auto load=[&](std::string_view data,std::string_view features="bone-rules") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=rules.ini\n";
        std::ofstream(dir/"rules.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    const std::string head="[NativeBoneRuleA]\nmodel=chr_a\nsource=Bip001_L_UpperArm\ntarget=Pad\n";
    load(head+"twist=1,0,0\nturn=0,0,1\nfactor=0.5\n","animation");
    CHECK(vm.stats().fallbackPacks==1 && vm.engine().boneRules.empty());
    for (const auto *bad:{"turn=0,0,1\nfactor=1","twist=1,0,0\nfactor=1","twist=1,0,0\nturn=0,0,1","twist=1,0,0\nswing=1,0,0\nturn=0,0,1\nfactor=1",
             "twist=0,0,0\nturn=0,0,1\nfactor=1","twist=1,0\nturn=0,0,1\nfactor=1","twist=1,0,0\nturn=0,0,1\nfactor=nan",
             "twist=1,0,0\nturn=0,0,1\nfactor=1\ncurve=0:0","twist=1,0,0\nturn=0,0,1\ncurve=0","twist=1,0,0\nturn=0,0,1\ncurve=10:0,0:5",
             "twist=1,0,0\nturn=0,0,1\ncurve=0:200","twist=1,0,0\nturn=0,0,1\ncurve=0:1\nlimit=0,1","twist=1,0,0\nturn=0,0,1\nfactor=1\nlimit=5,1",
             "twist=1,0,0\nturn=0,0,1\nfactor=1\nalong=0,1,0","twist=1,0,0\nturn=0,0,1\nfactor=1\nspeed=3","twist=1,0,0\ntwist=1,0,0\nturn=0,0,1\nfactor=1"}) {
        load(head+bad+"\n");
        CHECK(vm.stats().fallbackPacks==1 && vm.engine().boneRules.empty());
    }
    load(R"([Constants]
global $amount=0.5
global $outfit=1
[NativeBoneRulePad]
model=chr_0000_Example
source=Bip001_L_UpperArm
target=Pad_L
swing=0,0,2
turn=0,1,0
factor=0.5
limit=-10,40
strength=$amount
active=$outfit==1
[NativeBoneRuleStrap]
model=chr_0000_Example
source=Pad_L
target=Strap_L
twist=1,0,0
turn=1,0,0
curve=-90:-20, 0:0, 45 : 30
[Present]
if time>2
$amount=0
endif
if time>3
$amount=0.25
$outfit=2
endif
)");
    const auto &e=vm.engine();
    CHECK(!vm.stats().fallbackPacks && e.boneRules.size()==2 && e.boneRules[0].model=="chr_0000_Example" && !e.boneRuleRevision);
    const auto &pad=e.boneRules[0].rule,&strap=e.boneRules[1].rule;
    CHECK(pad.measure==BoneRule::Swing && near(pad.axis.z,1) && pad.target=="Pad_L" && strap.measure==BoneRule::Twist);
    CHECK(near(pad.added(40),20) && near(pad.added(80),40) && near(pad.added(170),40) && near(pad.added(-15),-7.5f) && near(pad.added(-100),-10));
    CHECK(near(strap.added(-45),-10) && near(strap.added(45),30) && near(strap.added(90),30));
    vm.present(Frame{1});
    CHECK(e.boneRuleRevision==1 && e.boneRuleValues[0].active && near(e.boneRuleValues[0].strength,.5f) && near(e.boneRuleValues[1].strength,1));
    vm.present(Frame{1});
    CHECK(e.boneRuleRevision==1);
    // No strength leaves the bone to the game.
    vm.present(Frame{2.5f});
    CHECK(e.boneRuleRevision==2 && !e.boneRuleValues[0].active && e.boneRuleValues[1].active);
    vm.present(Frame{4});
    CHECK(!e.boneRuleValues[0].active);
    return 0;
}
}
int main() {
    for (const auto test:{measures,orders,rigs,scripts}) if (const int line=test()) return line;
    std::cout<<"bone rule checks passed\n";
    return 0;
}
