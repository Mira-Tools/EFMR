#include "script/scripts.h"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<" "<<vm.diagnostics(3)<<"\n";return 1;}} while(0)

int main() {
    const auto mods=fs::absolute("motion-clock-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    Scripts vm;
    const auto load=[&](std::string_view data,std::string_view features="motion-clock") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=clock.ini\n";
        std::ofstream(dir/"clock.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
        return !vm.stats().fallbackPacks;
    };
    const std::string any="[NativeMotionClock]\nactive=$on\ntime=$t\nphase=$p\n";
    CHECK(!load(any,"animation"));
    for (const auto &bad:{"","set=My dance\n","time=t\n","time=$t\ntime=$t\n","time=$t\nphase=$t\n","speed=$t\n"})
        CHECK(!load("[NativeMotionClock]\n"+std::string(bad)));
    CHECK(!load("[Constants]\nglobal persist $t=1\n[NativeMotionClock]\ntime=$t\n"));
    CHECK(load(any+"[NativeMotionClockFan]\nset=My Dance\nactive=$fan\ntime=$fan_t\n[Present]\n$seen=$t\n"));
    const auto value=[&](const char *name) {return vm.value(std::string("$\\demo\\")+name);};
    vm.present(Frame{1});
    CHECK(value("on")==0 && value("t")==0 && value("p")==0);
    Frame f{2};
    f.performance={true,5,20,"my dance"};
    vm.present(f);
    CHECK(value("on")==1 && value("t")==5 && value("p")==.25f && value("seen")==5 && value("fan")==1 && value("fan_t")==5);
    f.time=3;
    f.performance={true,40,20,"Other"};
    vm.present(f);
    CHECK(value("on")==1 && value("p")==1 && value("fan")==0 && value("fan_t")==0);
    vm.present(Frame{4});
    CHECK(value("on")==0 && value("t")==0 && value("p")==0 && !vm.stats().errors);
    std::cout<<"motion clock checks passed\n";
}
