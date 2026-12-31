#include "control/binds.h"
#include "control/protocol.h"
#include "game/camera_settings.h"
#include "game/dance_settings.h"
#include "script/key_latch.h"
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>

using namespace ef;
using namespace ef::control;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while (0)

namespace {
int format() {
    const auto file=parse_binds("\xef\xbb\xbf; mine\r\n[binds]\r\n"
        "ctrl 1 = Mods\\Coat, red=1\\main.efvk, NativeAnimationWave, play\r\n"
        "Alt  Shift f5=Mods/Coat/menu.efpart,NativeMenuMain,button  12 secondary\r\n"
        "# another\r\nnumpad4 = a.efvk, NativeMenuMain, slider 3 -0.25\r\nup=a.efvk,s,toggle");
    CHECK(!file.wrong && file.binds.size()==4);
    const auto &wave=file.binds[0],&coat=file.binds[1],&tint=file.binds[2];
    CHECK(wave.chord=="ctrl 1" && wave.key=="1" && wave.pressed=="ctrl no_shift no_alt 1" && wave.kind==Bind::Play);
    CHECK(wave.source=="mods\\coat, red=1\\main.efvk" && wave.section=="nativeanimationwave" && wave.action=="play");
    CHECK(coat.chord=="shift alt f5" && coat.pressed=="no_ctrl shift alt f5" && coat.source=="mods\\coat\\menu.efpart");
    CHECK(coat.kind==Bind::Button && coat.control==12 && coat.secondary && coat.action=="button 12 secondary");
    CHECK(tint.kind==Bind::Slider && tint.control==3 && tint.step==-0.25f && tint.pressed=="no_ctrl no_shift no_alt numpad4");
    CHECK(!parse_binds("").wrong && parse_binds("[binds]").binds.empty() && !parse_binds("[binds]").wrong);
    const std::string head="[binds]\n; first\n";
    for (const char *bad:{"1","1=a,b","1=a,b,run","1=,b,play","1=a,,play","=a,b,play","ctrl=a,b,play","f10=a,b,play",
                          "ctrl ctrl 1=a,b,play","1 ctrl=a,b,play","win 1=a,b,play","xb_a=a,b,play","1=a,b,play now",
                          "1=a,b,button","1=a,b,button 0","1=a,b,button 1 third","1=a,b,button -1","1=a,b,slider 1",
                          "1=a,b,slider 1 0.5","1=a,b,slider 1 +0","1=a,b,slider 1 +nan","1=a,b,slider 1 +0.5x"})
        if (parse_binds(head+bad).wrong!=3) {std::cerr<<bad<<'\n';return 1;}
    CHECK(parse_binds(head+"shift ctrl a=a,b,play\nctrl shift a=a,b,stop").wrong==4);
    CHECK(parse_binds("1=a,b,play").wrong==1 && parse_binds("[binds]\n1=\xff,b,play").wrong);
    std::string many="[binds]\n";
    for (const char *mods:{"","ctrl ","shift ","alt "}) for (char c='a';c<='z';++c) many+=std::string(mods)+c+"=a,b,play\n";
    CHECK(parse_binds(many).binds.size()==104);
    for (char c='a';c<='z';++c) many+="ctrl alt "+std::string(1,c)+"=a,b,play\n";
    CHECK(parse_binds(many).wrong==130);
    return 0;
}

int chords() {
    // A press works a binding whose keys are all down and whose excluded ones are up.
    CHECK(answers("1","1") && answers("vk_f8 no_modifiers","f8") && answers("ctrl no_alt 1","ctrl 1") && answers("1","ctrl 1"));
    CHECK(!answers("no_modifiers 1","ctrl 1") && !answers("no_ctrl 1","ctrl 1") && !answers("shift 1","ctrl 1"));
    CHECK(!answers("ctrl 1","1") && !answers("ctrl","ctrl 1") && !answers("2 1","1") && !answers("no_2","1") && answers("no_2 1","1"));
    // Names are compared by key, and a plain modifier may be either side.
    CHECK(answers("pgup","prior") && answers("lctrl 1","ctrl 1") && !answers("rctrl 1","lctrl 1") && !answers("no_ctrl 1","lctrl 1"));
    CHECK(answers("no_lctrl 1","ctrl 1") && !answers("","1") && !answers("1","") && !answers("nothing 1","1"));
    return 0;
}

int use() {
    const auto root=fs::absolute("binds-case"),mods=root/"Mods",pack=mods/"Coat";
    fs::remove_all(root);
    fs::create_directories(pack);
    std::ofstream(pack/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,menu,menu-visuals,animation,animation-drivers,entry-parts\n"
                                         "entry=main.ini\npart=menu.efpart\n";
    std::ofstream(pack/"main.efvk")<<R"(namespace=Panel
[Constants]
global persist $outfit=0
global persist $tint=0.5
global $unlocked=0
[KeyScript]
key=ctrl f8
$outfit=0
[NativeAnimationWave]
duration=2
value=$wave
phase=$at
[NativeAnimationClock]
time=$clock
[NativeActionNext]
cycle=$outfit,3
[NativeActionReset]
set=$outfit,0
)";
    std::ofstream(pack/"menu.efpart")<<R"([NativeMenuMain]
active=1
design=1000,500
toggle=f7
button=1,50,50,100,80,none,NativeActionNext,NativeActionReset
slider=1,50,200,300,30,none,$tint,0,1,0.25
button=2,50,300,100,80,none,NativeActionNext
enabled_if=$unlocked
)";
    Scripts vm;
    vm.load(mods);
#undef CHECK
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<" "<<vm.diagnostics(4)<<log.str()<<"\n";return 1;}} while (0)
    std::ostringstream log;
    CHECK(vm.stats().nativeEntries==1 && !vm.stats().fallbackPacks && vm.animations().size()==2);
    Binds binds;
    camera::Settings cam;
    dance::Settings motion;
    auto configure=[&](std::string_view text,bool hunting=false) {
        std::ofstream(root/"efmr-binds.ini",std::ios::binary)<<text;
        log.str({});
        binds.configure(root,vm,cam,motion,hunting,log);
    };
    auto logged=[&](std::string_view text) {return log.str().find(text)!=std::string::npos;};
    // No file: nothing to do.
    binds.configure(root,vm,cam,motion,false,log);
    CHECK(binds.empty() && log.str().empty());

    configure(R"([binds]
1=Mods/Coat/main.efvk,NativeAnimationWave,toggle
2=Mods\Coat\main.efvk,NativeAnimationClock,toggle
3=Mods\Coat\main.efvk,NativeAnimationClock,stop
ctrl 1=Mods\Coat\menu.efpart,NativeMenuMain,button 1
ctrl 2=Mods\Coat\main.efvk,NativeMenuMain,button 1 secondary
4=Mods\Coat\menu.efpart,NativeMenuMain,button 3
right=Mods\Coat\menu.efpart,NativeMenuMain,slider 2 +0.1
left=Mods\Coat\menu.efpart,NativeMenuMain,slider 2 -0.1
f7=Mods\Coat\menu.efpart,NativeMenuMain,button 1
ctrl f8=Mods\Coat\menu.efpart,NativeMenuMain,button 1
f11=Mods\Coat\menu.efpart,NativeMenuMain,button 1
5=Mods\Coat\menu.efpart,NativeMenuMain,slider 1 +0.1
6=Mods\Gone\main.efvk,NativeAnimationWave,play
)");
    CHECK(binds.list().size()==13);
    for (size_t i=0;i<8;++i) CHECK(binds.list()[i].active());
    // The menu's toggle, a script key and the mods shortcut keep their keys,
    // and a target that is not loaded does nothing.
    CHECK(logged("conflict key=f7 action=button 1 section=nativemenumain source=mods\\coat\\menu.efpart with=menu 0\n"));
    CHECK(logged("conflict key=ctrl f8") && logged("with=script key 0\n") && logged("conflict key=f11") && logged("with=framework:mods_key\n"));
    CHECK(logged("target not found key=5") && logged("target not found key=6") && logged("ready key=ctrl 1"));

    // The motion keys come before them too.
    motion.keys[dance::Next]='1';
    configure("[binds]\n1=Mods/Coat/main.efvk,NativeAnimationWave,toggle\nctrl 1=Mods/Coat/main.efvk,NativeAnimationWave,stop\n");
    CHECK(logged("conflict key=1") && logged("with=motion:next\n") && logged("ready key=ctrl 1"));
    motion={};
    configure(R"([binds]
1=Mods/Coat/main.efvk,NativeAnimationWave,toggle
2=Mods\Coat\main.efvk,NativeAnimationClock,toggle
3=Mods\Coat\main.efvk,NativeAnimationClock,stop
ctrl 1=Mods\Coat\menu.efpart,NativeMenuMain,button 1
ctrl 2=Mods\Coat\main.efvk,NativeMenuMain,button 1 secondary
4=Mods\Coat\menu.efpart,NativeMenuMain,button 3
right=Mods\Coat\menu.efpart,NativeMenuMain,slider 2 +0.1
left=Mods\Coat\menu.efpart,NativeMenuMain,slider 2 -0.1
f7=Mods\Coat\menu.efpart,NativeMenuMain,button 1
ctrl f8=Mods\Coat\menu.efpart,NativeMenuMain,button 1
f11=Mods\Coat\menu.efpart,NativeMenuMain,button 1
5=Mods\Coat\menu.efpart,NativeMenuMain,slider 1 +0.1
6=Mods\Gone\main.efvk,NativeAnimationWave,play
)");

    float time=0;
    std::set<std::string> down;
    bool focused=true;
    auto frame=[&](std::set<std::string> keys={},float step=0.01f) {
        down=std::move(keys);
        Frame f;
        f.time=time+=step;
        f.width=1000;f.height=500;
        f.focused=focused;
        // As the key reader: every plain name is down, every no_ name is up.
        f.pressed=[&](std::string_view chord) {
            std::istringstream names{std::string(chord)};
            for (std::string name;names>>name;) {
                const bool inverse=name.starts_with("no_");
                if (down.contains(inverse?name.substr(3):name)==inverse) return false;
            }
            return true;
        };
        binds.sample(f,vm,&log);
        std::vector<ControlAction> actions(binds.actions().begin(),binds.actions().end());
        f.actions=actions;
        vm.present(f);
        binds.finish(actions,&log);
    };
    auto tap=[&](std::set<std::string> keys) {frame(keys);frame();};
    auto value=[&](std::string name) {return vm.value("$\\panel\\"+name);};
    auto near=[](float a,float b) {return std::abs(a-b)<1e-4f;};
    // A key held while the shortcuts are loaded has to be released first.
    frame({"1"});frame({"1"});
    CHECK(!vm.animations()[0].stopped);
    frame();
    // Drivers stop and start again; other clocks can only pause.
    tap({"1"});
    CHECK(vm.animations()[0].stopped);
    tap({"1"});
    CHECK(!vm.animations()[0].stopped && !vm.animations()[0].paused);
    tap({"2"});
    CHECK(vm.animations()[1].paused);
    tap({"2"});
    CHECK(!vm.animations()[1].paused);
    tap({"3"});
    CHECK(logged("User shortcut key=3 stop result=unsupported"));
    // The modifiers must match, and be down first. The menu stays closed.
    tap({"ctrl","1"});
    CHECK(value("outfit")==1 && !vm.animations()[0].stopped);
    tap({"ctrl","shift","1"});
    frame({"1","shift"});frame({"1","ctrl"});frame();
    CHECK(value("outfit")==1 && !vm.animations()[0].stopped);
    tap({"ctrl","2"});
    CHECK(value("outfit")==0 && logged("User shortcut key=ctrl 2 button 1 secondary result=ok"));
    tap({"4"});
    CHECK(logged("User shortcut key=4 button 3 result=unavailable"));
    // A slider moves once per press, repeats while held and stops at its end.
    tap({"right"});
    CHECK(near(value("tint"),0.6f));
    frame({"right"});frame({"right"},0.3f);
    CHECK(near(value("tint"),0.7f));
    frame({"right"},0.2f);
    CHECK(near(value("tint"),0.75f));
    frame({"right"},0.2f);frame();
    CHECK(value("tint")==0.75f);
    // Two actions of one menu run on two frames, in the order of the file.
    frame({"left","ctrl","1"});
    CHECK(value("outfit")==1);
    frame();frame({"left"});frame({"left"});frame();
    CHECK(near(value("tint"),0.65f));
    // Without the focus nothing happens, and a key held on return is ignored.
    focused=false;
    frame({"1"});
    focused=true;
    frame({"1"});frame({"1"});
    CHECK(!vm.animations()[0].stopped);
    frame();

    // Runtime shortcuts come first: the options, the capture and the camera.
    std::ofstream(root/"efmr-options.ini")<<"[native]\nhud_key=1\noutline_key=2\ncapture_key=ctrl f9\nskip_key=k\nmenu_only=on\n";
    vm.load(mods);
    cam=camera::parse_settings("[camera]\ntoggle=f9\npad_toggle=off\n");
    const std::string mine="=mods\\coat\\main.efvk,nativeanimationwave,play\n";
    const auto file="[binds]\n1"+mine+"2"+mine+"ctrl f9"+mine+"k"+mine+"f9"+mine+"shift 1"+mine+"ctrl f8"+mine+"w"+mine;
    configure(file,true);
    const auto list=binds.list();
    CHECK(list.size()==8 && list[0].row=="framework:hud_key" && list[1].row=="framework:outline_key");
    CHECK(list[2].row=="framework:capture" && list[3].row=="framework:skip" && list[4].row=="camera:toggle" && list[7].row=="camera:forward");
    // Script keys that menu_only silences give their keys up.
    CHECK(list[5].active() && list[6].active());
    configure(file);
    CHECK(binds.list()[2].active() && binds.list()[3].active());
    // The report lists them after every other shortcut.
    Hotkeys keys;
    vm.hotkeys(keys,{true,true,true,cam,false,false,false,&binds});
    const auto json=hotkeys_reply("h",3,false,keys);
    CHECK(json.find(R"({"id":"bind:0","key":"1","disabledBy":{"row":"framework:hud_key"},"source":"mods\\coat\\main.efvk",)"
                    R"("section":"nativeanimationwave","action":"play","found":true})")!=json.npos);
    CHECK(json.find(R"({"id":"bind:2","key":"ctrl f9","disabledBy":null,)")!=json.npos && json.ends_with("}]}"));
    Snapshot snapshot;
    vm.describe(snapshot);
    CHECK(list_reply("l",3,snapshot).find(R"("section":"nativeanimationwave")")!=std::string::npos);
    // A malformed file keeps the shortcuts, and removing it drops them.
    configure("[binds]\n1=x\n");
    CHECK(binds.list().size()==8 && logged("User shortcuts unrecognised at line 2, keeping previous selection"));
    fs::remove(root/"efmr-binds.ini");
    binds.configure(root,vm,cam,motion,false,log);
    CHECK(binds.empty());
    return 0;
}
}

int main() {
    if (const int r=format()) return r;
    if (const int r=chords()) return r;
    return use();
}
