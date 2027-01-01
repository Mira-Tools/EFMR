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
    // Who dances along.
    const auto guests=parse_settings("[motion]\ncast=chr_0001_a, chr_0002_b\nstand_ins=off\n");
    CHECK(guests.valid && guests.cast[0].empty() && guests.cast[1]=="chr_0001_a" && guests.cast[2]=="chr_0002_b" && !guests.standIns && none.standIns);
    for (const char *bad:{"cast=","cast=a,,b","cast=a b","cast=../a","cast=a,a,a,a,a,a,a,a","stand_ins=1"})
        CHECK(!parse_settings("[motion]\n"+std::string(bad)+"\n").valid);
    // Where the dancers stand.
    const auto moved=parse_settings("[motion]\nplace=0.5,-0.25, 1,90\nplace3=-5,2,5,-360\nplace_ground=off\nplace_next=f8\nplace_turn_left=numpad7\n");
    CHECK(moved.valid && moved.places[0]==(ef::motion::Spot{.5f,-.25f,1,90}) && moved.places[3]==(ef::motion::Spot{-5,2,5,0}) && !moved.ground &&
          moved.keys[PlaceNext]==VK_F8 && moved.keys[PlaceTurnLeft]==VK_NUMPAD7 && none.ground && none.places==Places{});
    for (const char *bad:{"place=1,2","place=1,1,1,1,1","place=6,0,0,0","place0=0,0,0,0","place9=0,0,0,0","place=,0,0,0","place1=0,0,0,0\nplace1=0,0,0,0"})
        CHECK(!parse_settings("[motion]\n"+std::string(bad)+"\n").valid);
    // Saving replaces only the places and keeps the rest to the letter.
    Places places{};
    places[0]={1,0,-.5f,45};
    places[2]={0,.125f,0,0};
    const auto fresh=with_places("",places);
    CHECK(parse_settings(fresh).places==places && fresh.starts_with("[motion]\r\nplace=1.000,0.000,-0.500,45.0\r\n"));
    const std::string file="; mine\n[motion]\n# keys\nplay = f9\n place = 1,1,1,1\nplace4=1,0,0,0\nfolder=Dances";
    const auto saved=with_places(file,places);
    CHECK(saved=="; mine\n[motion]\n# keys\nplay = f9\nplace=1.000,0.000,-0.500,45.0\nfolder=Dances\nplace2=0.000,0.125,0.000,0.0\n");
    CHECK(parse_settings(saved).places==places && parse_settings(saved).folder=="Dances" && with_places(saved,places)==saved);
    CHECK(with_places(saved,{})=="; mine\n[motion]\n# keys\nplay = f9\nfolder=Dances\n");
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
