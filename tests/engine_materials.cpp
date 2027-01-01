#include "game/material_lease.h"
#include "script/scripts.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
bool near(float a,float b) {return std::abs(a-b)<1e-5f;}

int leases() {
    using namespace materials;
    // Key 3 is a pass, whose state cannot be read. The material has no key 4.
    std::map<size_t,Value> material{{0,{.5f}},{1,{1,1,1,1}},{2,{1}},{3,{1}}};
    unsigned writes=0;
    Lease lease;
    auto apply=[&](std::vector<Want> wants) {
        lease.apply(wants,[&](size_t key,Value &out) {
            const auto found=material.find(key);
            if (found!=material.end()) out=found->second;
            return found!=material.end();
        },[&](size_t key,const Value &value) {++writes;material[key]=value;},[](size_t key){return key==3;});
    };
    apply({});
    CHECK(lease.empty() && !writes);
    apply({{0,{.8f}},{1,{1,0,0,1}},{4,{9}}});
    CHECK(material[0][0]==.8f && material[1]==Value({1,0,0,1}) && !material.contains(4) && writes==2 && lease.size()==2);
    apply({{0,{.8f}},{1,{1,0,0,1}}});
    CHECK(writes==2);
    // The first of two sections counts. The end of one hands over at once.
    apply({{0,{.9f}},{0,{.1f}}});
    CHECK(material[0][0]==.9f && material[1]==Value({1,1,1,1}) && writes==4);
    apply({{0,{.1f}}});
    CHECK(material[0][0]==.1f && writes==5);
    apply({});
    CHECK(material[0][0]==.5f && lease.empty());
    // A value that is already there needs no write, then or at the end.
    writes=0;
    apply({{2,{1}}});
    apply({});
    CHECK(!writes);
    apply({{2,{1}}});
    apply({{2,{0}}});
    apply({});
    CHECK(material[2][0]==1 && writes==2);
    // A pass that was only switched off comes back on, and the reverse.
    apply({{3,{0}}});
    CHECK(material[3][0]==0);
    apply({});
    CHECK(material[3][0]==1);
    apply({{3,{1}}});
    apply({});
    CHECK(material[3][0]==0);
    apply({{3,{1}}});
    apply({{3,{0}}});
    apply({{3,{1}}});
    apply({});
    CHECK(material[3][0]==1);
    return 0;
}

int scripts() {
    using Kind=EngineMaterial::Property;
    const auto mods=fs::absolute("engine-material-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    Scripts vm;
    auto load=[&](std::string_view data,std::string_view features="engine-materials,animation,animation-drivers") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=look.ini\n";
        std::ofstream(dir/"look.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    load("[NativeEngineMaterialA]\nmesh=S_a\nfloat=_X,1\n","engine-nodes");
    CHECK(vm.stats().fallbackPacks==1 && vm.engine().materials.empty());
    std::string many="mesh=S_a";
    for (int i=0;i<33;++i) many+="\nfloat=_X"+std::to_string(i)+",1";
    for (const auto &bad:std::vector<std::string>{"mesh=S_a","float=_X,1","mesh=S_a\nfloat=X,1","mesh=S_a\nfloat=_X","mesh=S_a\nfloat=_X,1,2",
             "mesh=S_a\ncolor=_X,1,2,3","mesh=S_a\nvector=_X,1,2,3,4,5","mesh=S_a\nkeyword=_lower,1","mesh=S_a\nkeyword=_X Y,1",
             "mesh=S_a\nqueue=1\nqueue=2","mesh=S_a\nslot=-1\nfloat=_X,1","mesh=S_a\nslot=0\nslot=1\nfloat=_X,1","mesh=a/b\nfloat=_X,1",
             "mesh=S_a\nfloat=_X,1\nfloat=_X,2","mesh=S_a\ncolor=_X,1,2,3,4\nvector=_X,1,2,3,4","mesh=S_a\nfloat=_X,","mesh=S_a\ntexture=_X,1",many}) {
        load("[NativeEngineMaterialBad]\n"+bad);
        CHECK(vm.stats().fallbackPacks==1 && vm.engine().materials.empty());
    }
    // Sliders, drivers, curves and conditions reach the same frame.
    load(R"([Constants]
global $outfit=2
global persist $gloss=0.25
[NativeAnimationPulse]
duration=2
phase=$phase
value=$glow
range=0,4
[NativeCurveTint]
source=$phase
target=$tint
samples=1,0
[NativeEngineMaterialSkirt]
mesh=S_actor_example_cloth_01_lod0
mesh=S_actor_example_cloth_01_lod1
slot=1
float=_Smoothness, $gloss*2
color=_BaseColor, $tint, 0, 0, 1
vector=_Tiling, 1, 1, $phase, 0
float=_EmissionWeight, $glow
keyword=_CLEARCOAT, $glow>1
pass=DepthOnly, $outfit==1
queue=3000.4
active=$outfit==2
[Present]
$gloss=$gloss
$outfit=2+(time>5)
)");
    const auto &e=vm.engine();
    CHECK(!vm.stats().fallbackPacks && !vm.stats().unprovided && e.materials.size()==1);
    const auto &rule=e.materials[0];
    CHECK(rule.meshes.size()==2 && rule.meshes[0]=="S_actor_example_cloth_01_lod0" && rule.slot==1 && rule.properties.size()==7 &&
          rule.section=="nativeenginematerialskirt");
    CHECK(rule.properties[1].kind==Kind::Color && rule.properties[1].name=="_BaseColor" && rule.properties[6].kind==Kind::Queue);
    CHECK(!e.materialValues[0].active && e.materialValues[0].values.size()==7);
    vm.present(Frame{1});
    const auto &v=e.materialValues[0].values;
    CHECK(e.materialRevision==1 && e.materialValues[0].active && near(v[0][0],.5f) && near(v[1][0],1) && near(v[1][3],1) &&
          !v[3][0] && !v[4][0] && !v[5][0] && v[6][0]==3000);
    vm.present(Frame{2});
    CHECK(e.materialRevision==2 && near(v[1][0],.5f) && near(v[2][2],.5f) && near(v[3][0],2) && v[4][0]==1);
    vm.present(Frame{2});
    CHECK(e.materialRevision==2);
    vm.present(Frame{6});
    CHECK(e.materialRevision==3 && !e.materialValues[0].active && !v[3][0]);
    // A value that is no number switches the whole section off.
    load("[Constants]\nglobal $zero=0\n[NativeEngineMaterialA]\nmesh=S_a\nfloat=_X,1/$zero\n[NativeEngineMaterialB]\nmesh=S_a\nqueue=99999\n"
         "[NativeEngineMaterialC]\nmesh=S_b\nqueue=-7\n");
    vm.present(Frame{1});
    CHECK(!vm.engine().materialValues[0].active && vm.engine().materialValues[1].values[0][0]==5000);
    CHECK(vm.engine().materialValues[2].values[0][0]==-1); // the shader's own queue
    std::error_code ec;
    fs::remove_all(mods.parent_path(),ec);
    return 0;
}
}

int main() {
    if (const int line=leases()) return line;
    return scripts();
}
