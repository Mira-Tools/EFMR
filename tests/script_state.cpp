#include "game/script_state.cpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
float get(const GameValues &v,GameValue name) {return v[size_t(name)];}

int observer() {
    using enum GameValue;
    state::Observer o;
    state::Now now;
    uint64_t ms=1000;
    // No world yet: it answers, and nothing holds.
    auto v=o.step(now,ms);
    CHECK(get(v,Ready)==1 && !get(v,InWorld) && !get(v,InUi) && !get(v,Loading));
    now.world=now.raining=true;
    now.rain=.4f;
    o.forget();
    // The first reading counts at once, a later change after 0.3 s.
    v=o.step(now,ms);
    CHECK(get(v,InWorld)==1 && get(v,Raining)==1 && get(v,RainIntensity)==.4f && !get(v,InCombat));
    now.fight=true;
    CHECK(!get(o.step(now,ms),InCombat) && !get(o.step(now,ms+=250),InCombat));
    now.fight=false;
    CHECK(!get(o.step(now,ms+=100),InCombat));
    now.fight=now.boss=true;
    CHECK(!get(o.step(now,ms+=100),InCombat) && !get(o.step(now,ms+=299),InBossFight));
    v=o.step(now,ms+=1);
    CHECK(get(v,InCombat)==1 && get(v,InBossFight)==1);
    // A gap between two attacks stays unseen.
    now.fight=now.boss=false;
    CHECK(get(o.step(now,ms+=50),InCombat)==1 && get(o.step(now,ms+=200),InCombat)==1);
    now.fight=true;
    CHECK(get(o.step(now,ms+=50),InCombat)==1 && !get(o.step(now,ms+=300),InBossFight));
    // The rain keeps its strength until it has stopped for good.
    now.raining=false;
    CHECK(get(o.step(now,ms),RainIntensity)==.4f);
    now.rain=NAN;
    CHECK(get(o.step(now,ms+=100),RainIntensity)==0 && get(o.step(now,ms),Raining)==1);
    CHECK(!get(o.step(now,ms+=300),Raining));
    // What the screen shows changes at once, one at a time.
    for (auto [flag,name]:{std::pair{&state::Now::menu,InUi},{&state::Now::cutscene,InCutscene},{&state::Now::dialog,InCutscene},
                           {&state::Now::video,InCutscene},{&state::Now::loading,Loading}}) {
        now.*flag=true;
        v=o.step(now,ms);
        CHECK(get(v,name)==1 && get(v,InWorld)+get(v,InUi)+get(v,InCutscene)+get(v,Loading)==1);
    }
    return 0;
}

int service() {
    auto &s=state::service();
    std::ostringstream log;
    const auto mods=fs::absolute("state-case/Mods");
    fs::create_directories(mods);
    Scripts vm;
    auto load=[&](std::string_view text) {std::ofstream(mods/"state.ini")<<"namespace=Demo\n"<<text;vm.load(mods);};
    // Nothing asks: nothing connects, logs or answers.
    load("[Present]\n$x=1\n");
    state::configure(vm,log);
    state::report(log);
    CHECK(!vm.stats().gameState && !s.link.wanted && log.str().empty() && state::values()==GameValues{});
    load("[Present]\n$x=game_in_combat*2+game_rain_intensity\nif game_state_ready\n$y=1\nendif\n$bad=game_unknown\n");
    state::configure(vm,log);
    CHECK(vm.stats().gameState && s.link.wanted && s.link.state==engine::Link::Pending);
    Frame f{1};
    f.game[size_t(GameValue::InCombat)]=1;
    f.game[size_t(GameValue::RainIntensity)]=.25f;
    vm.present(f);
    // An unknown name is a fault of its own line list, as before.
    CHECK(vm.value("$\\demo\\x")==2.25f && !vm.value("$\\demo\\y") && vm.stats().errors==1);
    f.game[size_t(GameValue::Ready)]=1;
    vm.present(f);
    CHECK(vm.value("$\\demo\\y")==1);
    // The main thread samples at most every 50 ms and old samples expire.
    s.link.mainThread=GetCurrentThreadId();
    state::sample(nullptr,0);
    CHECK(get(state::values(),GameValue::Ready)==1 && s.next>GetTickCount64());
    s.sampled-=state::expiry;
    CHECK(state::values()==GameValues{});
    // Another thread never touches the game.
    s.next=0;
    s.link.mainThread=0;
    state::sample(nullptr,0);
    CHECK(!s.next);
    load("[Present]\n$x=1\n");
    state::configure(vm,log);
    CHECK(!s.link.wanted && s.link.state==engine::Link::Idle && log.str()=="Game state for scripts on\nGame state for scripts off\n");
    std::error_code ec;
    fs::remove_all(mods.parent_path(),ec);
    return 0;
}
}

int main() {
    if (const int line=observer()) return line;
    return service();
}
