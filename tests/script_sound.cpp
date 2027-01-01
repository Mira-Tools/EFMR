#include "script/scripts.h"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<" "<<vm.diagnostics(3)<<"\n";return 1;}} while(0)

int main() {
    const auto mods=fs::absolute("sound-script-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    Scripts vm;
    const auto load=[&](std::string_view data,std::string_view features="native-sound") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=sound.ini\n";
        std::ofstream(dir/"sound.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    const std::string click="[NativeSoundClick]\nfile=click.wav\n";
    load(click,"animation");
    CHECK(vm.stats().fallbackPacks==1 && vm.sounds().empty());
    for (const auto &bad:{"","volume=1\n","file=a.wav\nfiles=b.wav\n","file=../../../a.wav\n","file=C:/a.wav\n","file=a.wav\nvolume=9\n",
             "file=a.wav\npitch=1,2,3\n","file=a.wav\nbus=other\n","file=a.wav\nloop=1\n","file=a.wav\nbone=Head\n","file=a.wav\nspeed=1\n",
             "file=a.wav\nspatial=on\nmin_distance=5\nmax_distance=2\n","files=a.wav,,b.wav\n"}) {
        load("[NativeSoundInvalid]\n"+std::string(bad));
        CHECK(vm.stats().fallbackPacks==1);
    }
    load(click+"[Present]\nsound.play=NativeSoundOther\n");
    CHECK(vm.stats().fallbackPacks==1);
    load(click+"[Present]\nsound.play=ResourceClick\n");
    CHECK(vm.stats().fallbackPacks==1);

    load(R"([Constants]
global $on=0
global $off=0
[NativeSoundClick]
file=Click.wav
[NativeSoundLine]
files=a.ogg, Sub/B.wav
pick=in_order
bus=voice
volume=0.5
pitch=0.9,1.1
spatial=on
model=chr_0000_Example_postmodel
bone=Bip001_Head
min_distance=2
max_distance=12
cooldown=3
fade=0.2
duck_music=on
loop=on
[CommandListOn]
$on=0
sound.play=NativeSoundLine
sound.play=NativeSoundLine
sound.play=NativeSoundClick
[Present]
if $on
run=CommandListOn
endif
if $off
$off=0
sound.play=NativeSoundLine
sound.stop=NativeSoundLine
endif
[KeyOn]
key=n
type=toggle
$on=1
[TextureOverrideDraw]
hash=12345678
match_index_count=3
sound.play=NativeSoundClick
)");
    CHECK(vm.stats().fallbackPacks==0 && vm.stats().nativeEntries==1 && vm.sounds().size()==2);
    const auto &line=vm.sounds()[1];
    CHECK(vm.sounds()[0].files.size()==1 && vm.sounds()[0].files[0]==dir/"Click.wav" && !vm.sounds()[0].spatial);
    CHECK(line.files.size()==2 && line.files[1]==dir/"Sub/B.wav" && line.pick==ScriptSound::InOrder && line.bus==ScriptSound::Voice);
    CHECK(line.volume==.5f && line.pitch[0]==.9f && line.pitch[1]==1.1f && line.spatial && line.loop && line.duck);
    CHECK(line.model=="chr_0000_Example_postmodel" && line.bone=="Bip001_Head" && line.closest==2 && line.farthest==12 && line.cooldown==3 && line.fade==.2f);

    vm.present(Frame{1});
    CHECK(vm.take_sounds().empty());
    Frame press{2};
    press.pressed=[](std::string_view key) {return key=="n";};
    vm.present(press);
    vm.present(Frame{3});
    auto events=vm.take_sounds();
    CHECK(events.size()==2 && events[0].sound==1 && !events[0].stop && events[1].sound==0 && vm.take_sounds().empty());
    // Every pass of a draw asks. The sound starts once.
    Input draw;
    draw.hash=0x12345678;draw.count=3;
    for (int n=0;n<5;++n) vm.execute(draw);
    events=vm.take_sounds();
    CHECK(events.size()==1 && events[0].sound==0 && !vm.stats().errors);
    std::cout<<"script sound checks passed\n";
}
