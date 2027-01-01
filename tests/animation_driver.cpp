#include "control/protocol.h"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<" "<<vm.diagnostics(3)<<"\n";return 1;}} while(0)

int main() {
    const auto mods=fs::absolute("driver-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    const auto write=[&](std::string_view data,std::string_view features="animation,animation-drivers") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=motion.ini\n";
        std::ofstream(dir/"motion.efvk")<<"namespace=Demo\n"<<data;
    };
    Scripts vm;
    auto value=[&](std::string name) {return vm.value("$\\demo\\"+name);};
    auto tick=[&](float t) {vm.present(Frame{t});};
    auto load=[&](std::string_view data) {write(data);vm.load(mods);};
    // Invalid instructions must leave the entire package on its legacy path.
    const auto driver="[NativeAnimationMove]\nduration=2\nphase=$p\n";
    write(driver,"animation");vm.load(mods);
    CHECK(vm.stats().fallbackPacks==1 && vm.animations().empty());
    for (const auto &bad:{"duration=0\nvalue=$w","duration=nan\nvalue=$w","base_frequency=-1\nvalue=$w",
             "duration=1\nbase_frequency=2\nvalue=$w","playback=once\nvalue=$w","duration=1\nwaveform=sine\nphase=$w",
             "duration=1\nvalue=$t\nbaseline=$t","duration=1\nvalue=$t\nplayback=other","duration=1\nphase=$p\nvalue=$p",
             "duration=1\nvalue=$t\n[Constants]\nglobal persist $t=1"}) {
        load("[NativeAnimationInvalid]\n"+std::string(bad));
        CHECK(vm.stats().fallbackPacks==1);
    }
    for (const auto &bad:{"source=$q\ntarget=$v\nsamples=1,nan,2","source=$x\nframe=0,$a\nframe=1,$b",
             "source=$x\ntarget=$q\nframe=1,2\nframe=0,3","source=$x\nframe=0,neutral\nframe=1,$x",
             "source=$x\nframe=0,neutral\nframe=1,$p\nframe=2,$p","source=$q\ntarget=$v\nsamples=1",
             "source=$x\ntarget=$a\nsamples=1,2\nframe=0,3","source=$p\ntarget=$q\nsamples=0,1\n[NativeCurveB]\nsource=$q\ntarget=$p\nsamples=0,1"}) {
        load("[NativeCurveInvalid]\n"+std::string(bad));
        CHECK(vm.stats().fallbackPacks==1);
    }

    // One-shot driver, manual hand-back and sampled property. Playback and
    // speed controls are generation-bound, and F10 does not advance time.
    const std::string once=R"([Constants]
global persist $amount=20
[NativeAnimationMove]
name=Move
playback=once
default_playing=false
duration=2
active=$active
time=$t
phase=$phase
finished=$done
playing=$runs
range=10,30
value=$out
baseline=$amount
[NativeCurveGlow]
source=$phase
target=$glow
samples=0,1,0.5
[Present]
$copy=$out+$glow
)";
    load(once);
    CHECK(!vm.stats().fallbackPacks && !vm.stats().unprovided && vm.animations().size()==1);
    CHECK(value("out")==20 && !value("active") && !value("runs") && vm.animations()[0].stopped);
    using namespace ef::control;
    Status status{true};
    status.generation=7;
    auto send=[&](std::string line) {
        auto parsed=parse("efmr/1 a "+line);
        if (parsed.error!=Error::None) return parsed.error;
        auto error=admit(parsed.request,status);
        return error==Error::None?animate(vm,parsed.request):error;
    };
    CHECK(send("stop 7")==Error::Malformed && send("stop 8 0")==Error::Stale);
    CHECK(send("stop 7 1")==Error::NotFound && send("pause 7 0")==Error::Inactive);
    CHECK(send("play 7 0")==Error::None && value("active")==1 && value("runs")==1 && value("out")==10);
    tick(9);tick(9.5f);
    CHECK(value("phase")==.25f && value("out")==15 && value("copy")==15.5f);
    CHECK(send("pause 7 0")==Error::None);tick(20);
    // A paused driver holds its pose but its clock does not run.
    CHECK(!value("runs") && value("active")==1);
    CHECK(value("phase")==.25f && send("speed 7 0 2")==Error::None && send("play 7 0")==Error::None);
    tick(20.25f);
    CHECK(value("phase")==.5f && value("glow")==1 && value("runs")==1);
    tick(22);
    CHECK(value("phase")==1 && value("done")==1 && !value("runs") && value("glow")==.5f && value("out")==30);
    CHECK(vm.animations()[0].paused && vm.animations()[0].finished);
    Snapshot snapshot;
    vm.describe(snapshot);
    const auto json=list_reply("a",7,snapshot);
    CHECK(json.find(R"("driven":true,"stopped":false,"finished":true)")!=json.npos);
    load(once);tick(60);
    CHECK(value("out")==30 && value("done")==1 && vm.animations()[0].speed==2);
    CHECK(send("play 7 0")==Error::None && !value("done") && value("phase")==0);
    tick(61);tick(61.25f);
    CHECK(value("out")==15);
    status.hidden=true;
    CHECK(send("stop 7 0")==Error::ModsHidden);
    status.hidden=false;
    CHECK(send("stop 7 0")==Error::None && value("out")==20 && !value("active") && !value("glow"));

    // EFF-style release on completion and BEM-style periodic waveforms.
    load(R"([Constants]
global $manual=8
[NativeAnimationRelease]
duration=2
playback=release
value=$return
baseline=$manual
[NativeAnimationSine]
base_frequency=0.5
waveform=sine
value=$pulse
[NativeAnimationStep]
base_frequency=0.5
waveform=step
value=$switch
[NativeAnimationJitter]
base_frequency=0.5
waveform=jitter
value=$noise
[NativeAnimationBounce]
base_frequency=0.5
waveform=pingpong
value=$bounce
[NativeAnimationFixed]
base_frequency=0
phase=$fixed
)");
    CHECK(!vm.stats().fallbackPacks && !vm.stats().unprovided);
    tick(0);tick(.5f);
    CHECK(value("pulse")==.5f && value("bounce")==.5f && !value("switch") && value("return")==.25f);
    const auto noise=value("noise");
    CHECK(noise>=0 && noise<1);
    tick(1);CHECK(value("switch")==1 && value("pulse")==1 && value("bounce")==1);
    tick(64000.5f);
    CHECK(value("return")==8 && vm.animations()[0].stopped && !value("fixed"));
    CHECK(value("noise")==noise && value("pulse")==.5f);

    // A signed deformation channel uses at most the two neighbouring weights.
    // Changing availability must never overwrite the saved slider.
    struct Vertex {float x,y,z;u32 token;};
    auto vertex=[&](const char *file,float x) {
        Vertex v{x,4,8,0xff123456};
        std::ofstream(dir/file,std::ios::binary).write(reinterpret_cast<const char *>(&v),sizeof(v));
    };
    vertex("base.buf",1);vertex("a.buf",3);vertex("b.buf",7);vertex("c.buf",13);
    write(R"([Constants]
global persist $level=0
global persist $enabled=1
[NativeMenuOutfit]
active=1
toggle=f7
design=200,100
slider=1,5,5,150,20,none,$level,0,1000
slider=1,5,35,150,20,none,$enabled,0,1
[NativeCurveBody]
source=$level
available_when=$enabled
frame=0,$small
frame=250,neutral
frame=500,$large
frame=1000,$wide
[ResourceBase]
stride=16
filename=base.buf
[ResourceA]
stride=16
filename=a.buf
[ResourceB]
stride=16
filename=b.buf
[ResourceC]
stride=16
filename=c.buf
[ResourceOut]
[TextureOverridePart]
hash=12481248
match_index_count=3
handling=skip
shape=ResourceOut,ResourceBase,ResourceA,$small,ResourceB,$large,ResourceC,$wide
vb0=ref ResourceOut
draw=from_caller
)","menu,shape-keys,animation-drivers");
    vm.load(mods);
    CHECK(!vm.stats().fallbackPacks && !vm.stats().unprovided && vm.animations().empty());
    auto slider=[&](u32 id,float level) {
        ControlAction input{ControlAction::Slider,0,id+1,false,level};
        Frame frame{1};
        frame.width=200;frame.height=100;
        frame.actions={&input,1};
        vm.present(frame);
        return input.outcome==ControlAction::Applied;
    };
    auto draw=[&]() {
        auto result=vm.execute(Input{0x12481248,3});
        if (result.failed || result.draws.size()!=1) return -100.f;
        auto bytes=result.draws[0].slots.vb[0].read();
        Vertex v{};
        if (bytes.size()!=sizeof(v)) return -101.f;
        std::memcpy(&v,bytes.data(),sizeof(v));
        if (v.y!=4 || v.z!=8 || v.token!=0xff123456) return -102.f;
        return v.x;
    };
    CHECK(draw()==3);
    CHECK(slider(0,125));
    CHECK(draw()==2);
    CHECK(slider(0,250) && draw()==1);
    CHECK(slider(0,750) && draw()==10 && value("large")==.5f && value("wide")==.5f);
    CHECK(slider(1,0) && draw()==1 && value("level")==750);
    CHECK(slider(1,1) && draw()==10 && slider(0,1000) && draw()==13);
    CHECK(!vm.stats().errors);
    return 0;
}
