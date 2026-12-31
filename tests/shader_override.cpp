#include "script/scripts.h"
#include "shader/module_hash.h"
#include <fstream>
#include <iostream>

using namespace ef;
#define CHECK(x) do { if (!(x)) { std::cerr<<"Failed line "<<__LINE__<<": "<<#x<<"\n";return 1;} } while (0)
int main() {
    const u32 words[]{0x07230203,0x00010300,1,2};
    CHECK(module_hash(words)==0x05712e0cf5df6c7cULL);
    const auto dir=std::filesystem::path("shader-override-case/Mods");
    std::filesystem::create_directories(dir);
    auto file=dir/"override.ini";
    std::ofstream(file)<<R"ini(namespace=Hooks
[Constants]
global $order=0
global $filter=0
global $unbound=0

[ShaderOverrideVertex]
hash=0x05712e0cf5df6c7c
filter_index=0.25
run=CommandListFirst
[CommandListFirst]
$order=$order*10+1
post $order=$order*10+5
[ShaderOverridePixel]
hash=01020304abcdef01
allow_duplicate_hash=true
$order=$order*10+2
post $order=$order*10+6
if ps == 1 && vs == 0.25
    $filter=1
endif
[ShaderOverrideExtra]
hash=01020304ABCDEF01
allow_duplicate_hash=true
if first_instance == 7
    handling=skip
endif
[TextureOverrideDraw]
hash=ffffffff
match_index_count=3
$order=$order*10+3
post $order=$order*10+4
[TextureOverrideBound]
hash=00000001
match_index_count=3
if vs === 0 && ps === null
    $unbound=1
endif

[ShaderOverrideEverything]
hash=ffffffffabcdef01
handling=skip
[ShaderOverrideFail]
hash=2222222222222222
$order=7
handling=skip
run=CommandListUnknown
[ShaderOverrideFilter]
hash=3333333333333333
filter_index=0
)ini";
    Scripts vm;
    vm.load(dir);
    constexpr uint64_t ps=0x01020304abcdef01ULL,vs=0x05712e0cf5df6c7cULL;
    CHECK(!vm.stats().invalid && vm.stats().shaderOverrides==6 && !vm.stats().shaderConflicts);
    CHECK(!vm.shader_overrides(0,0) && !vm.shader_overrides(0,0xabcdef01));
    auto hooks=vm.shader_overrides(vs,ps);
    CHECK(hooks && !hooks->skipOnly && hooks->commands.size()==3);
    Input draw{0xffffffff,3};
    draw.overrides=hooks.get();
    auto result=vm.execute(draw);
    CHECK(!result.failed && result.matched && !result.skip && result.draws.empty());
    CHECK(vm.value("$\\hooks\\order")==123456 && vm.value("$\\hooks\\filter")==1);
    draw.hash=draw.count=0;draw.vertices=3;draw.start=7;
    hooks=vm.shader_overrides(0,ps);
    draw.overrides=hooks.get();
    result=vm.execute(draw);
    CHECK(result.matched && result.skip && !result.failed && vm.value("$\\hooks\\order")==12345626);
    hooks=vm.shader_overrides(0,0xffffffffabcdef01ULL);
    draw.overrides=hooks.get();
    CHECK(hooks && hooks->skipOnly && vm.execute(draw).skip);
    hooks=vm.shader_overrides(0,0x2222222222222222ULL);
    draw.overrides=hooks.get();
    result=vm.execute(draw);
    CHECK(hooks && !hooks->skipOnly && result.failed && !result.skip && vm.value("$\\hooks\\order")==12345626);
    hooks=vm.shader_overrides(0,0x3333333333333333ULL);
    CHECK(hooks && hooks->pixel==0 && hooks->commands.empty() && !hooks->skipOnly);
    Input unbound{1,3};
    unbound.vertex.bound=true;
    CHECK(vm.execute(unbound).matched && vm.value("$\\hooks\\unbound")==1);

    std::ofstream(file)<<R"ini([ShaderOverrideShort]
hash=abcdef01
handling=skip
[ShaderOverrideUnknown]
hash=11111111abcdef01
match_unrecognised=1
handling=skip
[ShaderOverrideCondition]
hash=9999999999999999
condition=0
handling=skip
[ShaderOverrideDuplicate]
hash=4444444444444444
filter_index=17
[ShaderOverrideOther]
hash=4444444444444444
handling=skip
)ini";
    vm.load(dir);
    CHECK(vm.stats().invalid==2 && vm.stats().shaderConflicts==1);
    CHECK(vm.shader_overrides(0,0xabcdef01) && !vm.shader_overrides(0,0xabcdef0100000000ULL));
    CHECK(!vm.shader_overrides(0,0x9999999999999999ULL));
    CHECK(!vm.shader_overrides(vs,ps) && !vm.shader_overrides(0,0x11111111abcdef01ULL));
    hooks=vm.shader_overrides(0,0x4444444444444444ULL);
    CHECK(hooks && hooks->pixel==17 && hooks->skipOnly);
    // A DXBC-only filter translates locally. Multiple packs can disagree
    // on one projection without changing each other's command lists.
    const auto legacy=std::filesystem::absolute("shader-filter-case/Mods");
    for (auto sub:{"A","B","C","D","Native"}) std::filesystem::create_directories(legacy/sub);
    for (auto sub:{"A","B","C","D","Native"})
        std::ofstream(legacy/sub/"read.ini")<<"namespace="<<sub<<"\n[TextureOverrideIB]\nhash=10000001\n"
            "match_index_count=6\n$value=vs\n";
    std::ofstream(legacy/"A"/"vs.ini")<<"[ShaderOverridePose]\nhash=f11c7e1dbf876a69\nfilter_index=200\n";
    std::ofstream(legacy/"B"/"vs.ini")<<"[ShaderOverridePose]\nhash=bbc56f5c4a535c8e\nfilter_index=204\n";
    std::ofstream(legacy/"C"/"vs.ini")<<"[ShaderOverridePose]\nhash=f11c7e1dbf876a69\nfilter_index=200\n"
        "[ShaderOverrideAlt]\nhash=bbc56f5c4a535c8e\nfilter_index=204\n";
    std::ofstream(legacy/"D"/"vs.ini")<<"[ShaderOverrideHook]\nhash=f11c7e1dbf876a69\nfilter_index=200\nhandling=skip\n"
        "[ShaderOverrideDirect]\nhash=303f45d5266d0369\nhash_vulkan=0x9999999900000001\nfilter_index=17\n";
    std::ofstream(legacy/"Native"/"ef-vulkan.mod")<<"version=1\nrequires=base-textures\nentry=n.ini\n";
    std::ofstream(legacy/"Native"/"n.efvk")<<"[ShaderOverrideNative]\nhash=f11c7e1dbf876a69\nfilter_index=200\n";
    vm.load(legacy);
    CHECK(vm.stats().invalid==0 && vm.stats().legacyVertexFilters==4);
    CHECK(!vm.shader_overrides(0x303f45d5266d0369ull,0));
    Input pose{0x10000001,6};
    pose.vertex.bound=true;
    pose.legacyVertex=CrossIBVertex::Pose;
    auto projected=vm.execute(pose);
    CHECK(projected.matched && !projected.skip && !projected.failed);
    CHECK(vm.value("$\\a\\value")==200 && vm.value("$\\b\\value")==204);
    CHECK(vm.value("$\\c\\value")==0 && vm.value("$\\d\\value")==0 && vm.value("$\\native\\value")==0);
    pose.vertexFilter=23;
    CHECK(vm.execute(pose).matched && vm.value("$\\a\\value")==23 && vm.value("$\\b\\value")==23);
    pose.vertex.filterSet=true;
    CHECK(vm.execute(pose).matched && vm.value("$\\a\\value")==200 && vm.value("$\\d\\value")==23);
    pose.vertex.filterSet=false;
    pose.vertexFilter=-1;
    auto direct=vm.shader_overrides(0x9999999900000001ull,0);
    CHECK(direct && direct->vertex==17);
    pose.overrides=direct.get();
    CHECK(vm.execute(pose).matched && vm.value("$\\a\\value")==17);
    pose.overrides=nullptr;
    pose.legacyVertex=CrossIBVertex::None;
    CHECK(vm.execute(pose).matched && vm.value("$\\a\\value")==0);
    std::cout<<"Exact shader filters, scoped vertex projection and reload passed\n";
}
