#include "game/dance_settings.h"
#include <windows.h>
#include <fstream>
#include <iostream>

using namespace ef::dance;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

int main() {
    const Settings none;
    CHECK(!none.present && none.enabled && none.valid && !none.keys[Toggle]);
    const auto s=parse_settings("\xef\xbb\xbf; note\r\n[motion]\r\nplay=f9\r\nnext = f10x\r\n");
    CHECK(!s.valid);
    const auto full=parse_settings("[motion]\nenabled=on\nplay=f9\npause=off\nnext=numpad6\nprevious=numpad4\nfolder=Dances\nloop=on\n"
        "camera=off\nmusic=off\nface=off\nsquad=on\nstop_on_move=off\nstop_in_fight=off\nvolume=0.25\nfade=0\n"
        "camera_distance=1.5\ncamera_height=-0.2\ncamera_fov=5\n"
        "skirt=off\nskirt_bones=Skirt_F, ribbon\nskirt_gravity=0.4\nskirt_follow=0.5\nskirt_smoothing=0\nskirt_radius=1.1\n");
    const ef::motion::SkirtSettings shape{.4f,.5f,0,1.1f};
    CHECK(!full.skirt && full.skirtBones==(std::vector<std::string>{"Skirt_F","ribbon"}) && full.skirtShape==shape && none.skirt && none.skirtBones.empty());
    CHECK(parse_settings("[motion]\nskirt_bones=auto\n").valid && parse_settings("[motion]\nskirt_bones=auto\n").skirtBones.empty());
    CHECK(full.valid && full.present && full.keys[Toggle]==VK_F9 && !full.keys[Pause] && full.keys[Next]==VK_NUMPAD6 && full.names[Toggle]=="f9");
    CHECK(full.folder=="Dances" && full.loop && !full.camera && !full.music && !full.face && none.face && full.squad && !full.stopOnMove && !full.stopInFight);
    CHECK(full.volume==.25f && full.fade==0 && full.cameraDistance==1.5f && full.cameraHeight==-.2f && full.cameraFov==5);
    for (const char *bad:{"","play=f9\n","[motion]\nplay=f9\nnext=f9\n","[motion]\nvolume=2\n","[motion]\nvolume=nan\n",
             "[motion]\nfolder=..\n","[motion]\nfolder=a/b\n","[motion]\nfolder=C:\n","[motion]\nloop=on\nloop=on\n",
             "[motion]\nunknown=1\n","[motion]\nskirt_bones=\n","[motion]\nskirt_bones=a,,b\n","[motion]\nskirt_radius=3\n","[other]\nloop=on\n","[motion]\nplay=nokey\n"}) CHECK(!parse_settings(bad).valid);

    namespace fs=std::filesystem;
    const auto dir=fs::absolute("dance-case");
    fs::create_directories(dir);
    fs::remove(dir/"efmr-motion.ini");
    CHECK(!read_settings(dir,full).present);
    std::ofstream(dir/"efmr-motion.ini")<<"[motion]\nbroken\n";
    const auto kept=read_settings(dir,full);
    CHECK(!kept.valid && kept.folder=="Dances");
    std::ofstream(dir/"efmr-motion.ini")<<"[motion]\nvolume=1\n";
    CHECK(read_settings(dir,full).volume==1 && read_settings(dir,full).valid);
    std::cout<<"dance settings checks passed\n";
}
