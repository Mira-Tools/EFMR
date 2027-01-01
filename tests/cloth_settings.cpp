#include "game/cloth_settings.h"
#include <cmath>
#include <fstream>
#include <iostream>

using namespace ef::cloth;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

int main() {
    CHECK(!Settings{}.active());
    const auto s=parse_settings("\xef\xbb\xbf; note\r\n[cloth]\r\nwhen=motion\r\n[skirt]\r\nbones=Skirt_F, coat\r\nstiffness=1.5\r\ngravity = 2\r\n"
        "[rest]\r\nwind=0\r\nmax_speed=4\r\n");
    CHECK(s.valid && s.active() && s.motionOnly && s.groups.size()==2);
    CHECK(s.groups[0].bones==(std::vector<std::string>{"skirtf","coat"}) && s.groups[0].values[Stiffness]==1.5f && !s.groups[0].values[Wind]);
    CHECK(s.find({"bip001","skirtfl01"})==&s.groups[0] && s.find({"hair01"})==&s.groups[1] && s.find({})==&s.groups[1]);
    CHECK(!parse_settings("[skirt]\nbones=skirt\ngravity=1\n").find({"hair"}));
    CHECK(!parse_settings("[cloth]\nenabled=off\n[a]\nwind=0\n").active() && !parse_settings("[cloth]\n").active());
    for (const char *bad:{"","wind=1\n","[cloth]\nwhen=never\n","[cloth]\nwind=1\n","[a]\nwind=11\n","[a]\nwind=nan\n","[a]\nwind=-1\n",
             "[a]\nwind=1\nwind=1\n","[a]\nother=1\n","[a]\n[A]\n","[a\n","[a]\nbones=\n","[a]\nbones=x,,y\n","[a]\nweight=2\n"})
        CHECK(!parse_settings(bad).valid);

    // A factor of the game's value, within what the game accepts.
    Held h;
    CHECK(h.take(.4f,Stiffness,1.5f)==.4f*1.5f && h.game==.4f);
    // Again with our own value in place, it stays the same.
    CHECK(h.take(h.ours,Stiffness,1.5f)==.4f*1.5f && h.game==.4f);
    // The game wrote another one: that is the new one to return to.
    CHECK(h.take(.2f,Stiffness,1.5f)==.2f*1.5f && h.game==.2f);
    CHECK(h.leave(h.ours)==.2f && !h.leave(h.ours));
    h.take(.9f,Damping,5);
    CHECK(h.ours==1 && !h.leave(.5f));
    // Values that the game itself has out of range are left possible.
    h={};
    CHECK(h.take(30,Gravity,1)==30 && h.take(30,Gravity,.5f)==15);
    h={};
    CHECK(h.take(2,Speed,5)==5 && h.leave(5)==2);

    namespace fs=std::filesystem;
    const auto dir=fs::absolute("cloth-case");
    fs::create_directories(dir);
    fs::remove(dir/"efmr-cloth.ini");
    CHECK(!read_settings(dir,s).present && read_settings(dir,s).valid);
    std::ofstream(dir/"efmr-cloth.ini")<<"broken\n";
    CHECK(!read_settings(dir,s).valid && read_settings(dir,s).groups.size()==2);
    std::cout<<"cloth settings checks passed\n";
}
