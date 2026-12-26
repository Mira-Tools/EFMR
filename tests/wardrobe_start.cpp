#include "script/setup.h"
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do { if (!(x)) { std::cerr<<"line "<<__LINE__<<" "<<vm.diagnostics(4)<<"\n";return 1; } } while (0)
int main() {
    const auto mods=fs::path("wardrobe-start-case/Mods"),pack=mods/"hero";
    fs::create_directories(pack);
    std::ofstream(pack/"ef-vulkan.mod")<<"version=1\nrequires=base-textures\nentry=mesh.ini\nentry=body.ini\nentry=core.ini\n";
    std::ofstream(pack/"core.efvk")<<R"(namespace=Demo\Hero\ModularMenuMod\Core
[Constants]
global $Active=0
global $RecalculateShapeKeys=2
global $BaseBodyModuleLoaded=0
global $ticks=0
[Present]
$ticks=$ticks+1
)";
    std::ofstream(pack/"body.efvk")<<R"(namespace=Demo\Hero\ModularMenuMod\Body
[Constants]
global $prepares=0
[Present]
if $\Demo\Hero\ModularMenuMod\Core\Active >= 1
    $\Demo\Hero\ModularMenuMod\Core\BaseBodyModuleLoaded=1
    $prepares=$prepares+1
endif
)";
    const auto mesh=R"(namespace=Demo\Hero\ModularMenuMod\EFMI_default
[Constants]
global $mod_enabled=0
global $object_detected=0
[Present]
if $object_detected
    if $mod_enabled
        post $object_detected=0
    else
        $mod_enabled=1
    endif
endif
[TextureOverrideHero]
hash=addecade
match_index_count=120
$object_detected=1
if $mod_enabled && $\Demo\Hero\ModularMenuMod\Core\BaseBodyModuleLoaded
    handling=skip
endif
)";
    std::ofstream(pack/"mesh.efvk")<<mesh;
    Scripts vm;
    vm.load(mods);
    CHECK(!vm.stats().invalid && !vm.stats().fallbackPacks);
    const auto count="$\\demo\\hero\\modularmenumod\\body\\prepares";
    CHECK(!ScriptSetup::prepare_cloth(vm));
    CHECK(!vm.execute(Input{0xaddecade,121}).matched && vm.value(count)==0);
    CHECK(vm.execute(Input{0xaddecade,120}).skip && vm.value(count)==1);
    CHECK(vm.execute(Input{0xaddecade,120}).skip && vm.value(count)==1);
    CHECK(vm.value("$\\demo\\hero\\modularmenumod\\core\\active")==0);
    CHECK(vm.value("$\\demo\\hero\\modularmenumod\\core\\ticks")==0);
    vm.present();
    CHECK(vm.value("$\\demo\\hero\\modularmenumod\\core\\ticks")==1 && vm.value(count)==1);
    // A conditional registration must retain its author-defined timing.
    std::string guarded=mesh;
    guarded.replace(guarded.find("if $object_detected"),19,"if $object_detected && $mod_enabled");
    std::ofstream(pack/"mesh.efvk")<<guarded;
    vm.load(mods);
    CHECK(!vm.execute(Input{0xaddecade,120}).skip && vm.value(count)==0);
    CHECK(!vm.stats().errors && !vm.stats().invalid);
}
