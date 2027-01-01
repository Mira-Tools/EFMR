#include "game/dash_state.h"
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <set>

using namespace ef::dash;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

int main() {
    // The file.
    const auto good=parse_settings("\xef\xbb\xbf; note\r\n[Dash]\r\nenabled = on\r\nchr_0013_Aglina = On\r\nchr_0035_liino=off\r\n");
    CHECK(good.valid && good.active() && good.says("chr_0013_aglina")==true && good.says("chr_0035_liino")==false && !good.says("chr_1"));
    CHECK(!parse_settings("[dash]\nenabled=off\na=on\n").active() && parse_settings("[dash]\n").valid && !parse_settings("[dash]\n").active());
    for (const char *bad:{"","enabled=on\n","[other]\nenabled=on\n","[dash]\nenabled\n","[dash]\nenabled=yes\n","[dash]\nenabled=on\nenabled=on\n",
                          "[dash]\na=on\nA=off\n","[dash]\na b=on\n","[dash]\n=on\n","[dash]\n[dash]\n","[dash]\n\xe4\xb8\xad=on\n"})
        CHECK(!parse_settings(bad).valid);
    const auto root=fs::absolute("dash-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root);
    CHECK(read_settings(root,good)==Settings{} && !read_settings(root,good).active());
    std::ofstream(root/"efmr-dash.ini")<<"[dash]\nenabled=on\nx=maybe\n";
    const auto kept=read_settings(root,good);
    CHECK(!kept.valid && kept.characters==good.characters && kept.enabled);
    CHECK(character_of("chr_0013_aglina_postmodel")=="chr_0013_aglina" && character_of("Chr_0013_Aglina_skin01(Clone)")=="chr_0013_aglina" &&
          character_of("chr_0013_aglina(Clone)")=="chr_0013_aglina" && character_of("npc_1")=="npc_1" && character_of("chr_9")=="chr_9");

    // Every reason lets go at once. Only the end of the clip does not.
    CHECK(judge({})==Release::None);
    const std::vector<std::pair<Release,std::function<void(Facts &)>>> table{
        {Release::Off,[](Facts &f) {f.wanted=false;}},
        {Release::Yielded,[](Facts &f) {f.yielded=true;}},
        {Release::Scene,[](Facts &f) {f.scene=true;}},
        {Release::Gone,[](Facts &f) {f.exists=false;}},
        {Release::Switched,[](Facts &f) {f.leads=false;}},
        {Release::Hidden,[](Facts &f) {f.shown=false;}},
        {Release::Dead,[](Facts &f) {f.alive=false;}},
        {Release::Hit,[](Facts &f) {f.hit=true;}},
        {Release::Hit,[](Facts &f) {f.stunned=true;}},
        {Release::Hit,[](Facts &f) {f.mode=16;}},
        {Release::Skill,[](Facts &f) {f.skill=true;}},
        {Release::Skill,[](Facts &f) {f.mode=25;}},
        {Release::Action,[](Facts &f) {f.action=true;}},
        {Release::Jump,[](Facts &f) {f.mode=3;}},
        {Release::Jump,[](Facts &f) {f.mode=4;}},
        {Release::Jump,[](Facts &f) {f.mode=5;}},
        {Release::Jump,[](Facts &f) {f.mode=27;}},
        {Release::Jump,[](Facts &f) {f.mode=41;}},
        {Release::Fall,[](Facts &f) {f.mode=2;}},
        {Release::Fall,[](Facts &f) {f.mode=15;}},
        {Release::Teleport,[](Facts &f) {f.mode=8;}},
        {Release::Teleport,[](Facts &f) {f.teleported=true;}},
        {Release::Ended,[](Facts &f) {f.ended=true;}},
        {Release::KeyUp,[](Facts &f) {f.pressed=false;}},
        {Release::Exhausted,[](Facts &f) {f.exhausted=true;}},
        {Release::Stopped,[](Facts &f) {f.sprinting=false;}},
        {Release::Stopped,[](Facts &f) {f.moving=false;}},
        {Release::Again,[](Facts &f) {f.again=true;}},
        {Release::Again,[](Facts &f) {f.now=Facts::Sprint;f.next=Facts::Special;f.again=true;}},
        {Release::Again,[](Facts &f) {f.now=Facts::Sprint;f.next=Facts::Dash;}},
        {Release::Again,[](Facts &f) {f.now=Facts::Dash;}},
        {Release::Turn,[](Facts &f) {f.mode=21;}},
        {Release::Turn,[](Facts &f) {f.mode=22;}},
        {Release::Climb,[](Facts &f) {f.mode=17;}},
        {Release::Unknown,[](Facts &f) {f.mode=14;}},
        {Release::Unknown,[](Facts &f) {f.mode=0;}},
        {Release::Unknown,[](Facts &f) {f.mode=12345;}},
        {Release::Unknown,[](Facts &f) {f.now=Facts::Other;}},
        {Release::Unknown,[](Facts &f) {f.now=Facts::Nothing;}},
        {Release::Unknown,[](Facts &f) {f.now=Facts::Sprint;f.next=Facts::Other;}},
    };
    std::set<Release> covered;
    for (size_t i=0;i<table.size();++i) {
        Facts f;
        table[i].second(f);
        if (judge(f)!=table[i].first) {std::cerr<<"row "<<i<<" gives "<<release_name(judge(f))<<"\n";return 1;}
        // Nothing else that happens in the same frame keeps it.
        for (const auto &other:table) {
            auto both=f;
            other.second(both);
            CHECK(judge(both)!=Release::None);
        }
        covered.insert(table[i].first);
    }
    // Of the movement modes only the ground and the dash itself go on.
    for (int mode=-1;mode<256;++mode) {
        Facts f;
        f.mode=mode;
        CHECK((judge(f)==Release::None)==(mode==1 || mode==20));
    }
    for (size_t i=1;i<size_t(Release::Count);++i) {
        const auto reason=Release(i);
        CHECK(covered.contains(reason) || reason==Release::Failed);
        CHECK(!release_name(reason).empty() && fade_of(reason)>=0 && fade_of(reason)<=.25f);
    }
    // What the game itself lets follow, and the way into the dash.
    for (const auto &[now,next]:{std::pair{Facts::Special,Facts::Sprint},{Facts::Sprint,Facts::Nothing},{Facts::Dash,Facts::Special},{Facts::Other,Facts::Special}}) {
        Facts f;
        f.now=now;
        f.next=next;
        CHECK(judge(f)==Release::None);
    }
    CHECK(!teleported(.2f,1/60.f) && !teleported(3,.2f) && teleported(4,1/60.f) && teleported(40,1));

    // The dash of chr_0013_aglina as the documentation lists it: a prop that
    // shows at once and hides after 2.4 s, and two effects.
    using enum Action::Kind;
    const std::vector<Action> wings{{ShowProp,0,0},{HideProp,0,2.4f},{Effect,0,0},{Effect,1,0}};
    auto c=understand(wings,3.4667f);
    CHECK(c.blocker.empty() && std::abs(c.ending-2.15f)<1e-4f && c.parts.empty() && !c.late(0) && c.late(2.4f));
    // One with parts of the model and a surface that changes only in the end.
    c=understand(std::vector<Action>{{ShowPart,1,0},{ShowPart,2,.1f},{HidePart,3,0},{Effect,0,0},{Material,4,1.5667f},{Effect,14,1.6f},{HidePart,1,2.2f},
                                     {HidePart,2,2.2f},{ShowPart,3,2.2f},{Harmless}},2.8833f);
    CHECK(c.blocker.empty() && std::abs(c.ending-1.3167f)<1e-3f && c.parts==(std::vector<std::pair<int,bool>>{{1,true},{2,true},{3,false}}));
    // Without a hint the last part of the clip is its end, and always the very last.
    CHECK(std::abs(understand({},3).ending-1.8f)<1e-5f && std::abs(understand(std::vector<Action>{{HideProp,0,2.9f}},3).ending-2.4f)<1e-5f);
    const auto blocked=[](Action a) {return !understand(std::vector<Action>{std::move(a)},3).blocker.empty();};
    CHECK(blocked({Material,0,0,false,true}) && !blocked({Material,0,0}) && blocked({Effect,0,0,true}) && blocked({HideProp,0,.7f}));
    CHECK(understand(std::vector<Action>{{Other,0,0,false,false,"HorseAnimDriver"}},3).blocker=="has HorseAnimDriver" && !understand({},1).blocker.empty());

    // Who goes on.
    const Content fine=understand(wings,3.4667f),bad=understand(std::vector<Action>{{Other,0,0,false,false,"X"}},3);
    CHECK(verdict("chr_0013_aglina",false,false,nullptr).support==Support::None && verdict("chr_0013_aglina",true,true,&fine).support==Support::Looping);
    CHECK(verdict("chr_0013_aglina",true,false,nullptr).support==Support::Verified && verdict("chr_0013_aglina",true,false,&fine).support==Support::Verified);
    // An update of the game can put something new into a verified one.
    CHECK(verdict("chr_0013_aglina",true,false,&bad).support==Support::No && verdict("chr_0036_jsspsi",true,false,&fine).support==Support::No);
    CHECK(verdict("chr_0099_new",true,false,nullptr).support==Support::Unseen && verdict("chr_0099_new",true,false,&fine).support==Support::Untested &&
          verdict("chr_0099_new",true,false,&bad).reason=="has X");
    Settings s;
    s.present=s.enabled=true;
    s.characters={{"yes",true},{"no",false}};
    for (const auto support:{Support::None,Support::Looping,Support::Unseen,Support::No}) CHECK(!goes_on(s,"yes",support) && !goes_on(s,"x",support));
    CHECK(goes_on(s,"x",Support::Verified) && !goes_on(s,"no",Support::Verified) && !goes_on(s,"x",Support::Untested) && goes_on(s,"yes",Support::Untested));
    s.enabled=false;
    CHECK(!goes_on(s,"yes",Support::Verified));

    // The energy of the game: nothing for a second after the dash, then a
    // third per second. Both sides of the measure say the same.
    Energy e;
    for (const bool held:{false,true}) {
        float energy=3,since=0;
        for (int f=0;f<60*4;++f) {
            const float before=energy;
            if (!f) energy-=1;
            else if (since>1) energy+=1/180.f;
            e.sample(held,since,before,energy,3,1/60.f);
            since+=1/60.f;
        }
    }
    CHECK(e.side(true).costs==1 && e.side(false).costs==1 && std::abs(e.side(true).paid-1)<1e-6 && e.rates(true)==e.rates(false));
    const auto &third=e.side(true).by[2];
    CHECK(e.side(true).by[0].gain==0 && std::abs(third.gain/third.time-1/3.)<1e-3 && e.rates(true).starts_with("0s +0.000 1s +0.3"));
    // At the maximum nothing can come back.
    Energy full;
    for (int f=0;f<60;++f) full.sample(true,2,3,3,3,1/60.f);
    CHECK(full.rates(true).empty());
}
