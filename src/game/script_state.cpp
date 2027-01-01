#include "script_state.h"
#include "camera.h"
#include "game_state.h"
#include "world_tick.h"
#include "script/scripts.h"
#include <algorithm>
#include <cmath>
#include <ostream>

namespace ef::state {
namespace {
using namespace il2cpp;
constexpr uint64_t interval=50;
// Without a sample for this long the game does not tick its world.
constexpr uint64_t expiry=2000;
constexpr unsigned failureLimit=30;

float level(float x) {return std::isfinite(x)?std::max(x,0.f):0.f;}
}

GameValues Observer::step(const Now &now,uint64_t ms) {
    if (!primed) {
        primed=true;
        combat.start(now.fight);
        boss.start(now.boss);
        rain.start(now.raining);
        snow.start(now.snowing);
    }
    GameValues out{};
    auto set=[&](GameValue name,float value) {out[size_t(name)]=value;};
    using enum GameValue;
    const bool story=now.video || now.cutscene || now.dialog;
    set(Ready,1);
    // One of these at most describes the screen, none before a world exists.
    set(Loading,now.loading);
    set(InCutscene,story && !now.loading);
    set(InUi,now.world && now.menu && !now.away());
    set(InWorld,now.world && !now.menu && !now.away());
    set(InCombat,combat.update(now.fight,ms));
    set(InBossFight,boss.update(now.boss,ms));
    const bool raining=rain.update(now.raining,ms),snowing=snow.update(now.snowing,ms);
    set(Raining,raining);
    set(RainIntensity,raining?level(now.rain):0);
    set(Snowing,snowing);
    set(SnowIntensity,snowing?level(now.snow):0);
    return out;
}

namespace {
struct Service {
    engine::Live game;
    engine::Link link;
    Reader reader;
    std::string lacking;
    engine::Call<void(Object,float)> tick;
    engine::Call<void(Object)> update;
    std::atomic<bool> wanted{},broken{};
    std::mutex guard;
    GameValues latest{};
    uint64_t sampled{};
    // Main thread only.
    Observer observer;
    uint64_t next{};
    unsigned failing{};
    // Render thread only.
    struct Snapshot {
        int state{};
        GameValues values{};
        bool broken{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Service &service() {static auto *s=new Service;return *s;}

void sample(void *,float) {
    auto &s=service();
    if (!s.wanted.load(std::memory_order_relaxed) || s.broken.load(std::memory_order_relaxed) || !s.link.on_main()) return;
    const auto now=GetTickCount64();
    if (now<s.next) return;
    // After a pause the last state says nothing about the present one.
    if (now-s.next>expiry) s.observer.forget();
    s.next=now+interval;
    try {
        auto read=s.reader.read(s.game);
        // A page can stop the time instead, as the free camera does.
        read.menu|=read.world && read.timeScale<=.001f && !camera::frozen();
        const auto values=s.observer.step(read,now);
        std::lock_guard lock(s.guard);
        s.latest=values;
        s.sampled=now;
        s.failing=0;
    } catch (...) {
        if (++s.failing>=failureLimit) s.broken=true;
    }
}

bool discover(engine::Binder &b) {
    auto &s=service();
    s.game.bind(b);
    b.call(s.tick,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (!s.link.missing.empty()) return false;
    s.lacking.clear();
    b.optional=&s.lacking;
    s.reader.bind(b);
    s.reader.bind_scenery(b);
    b.want(s.update,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    if (!world::attach(reinterpret_cast<void *>(s.tick.fn),world::State,&sample)) {
        s.link.missing="TailLateTick hook";
        return false;
    }
    // Menus can stop the ticks of the world.
    if (!world::attach_paused(reinterpret_cast<void *>(s.update.fn),world::State))
        s.lacking+=s.lacking.empty()?"LateUpdate hook":",LateUpdate hook";
    return true;
}
}

void configure(const Scripts &scripts,std::ostream &log) {
    auto &s=service();
    const bool wanted=scripts.stats().gameState,before=s.wanted.exchange(wanted);
    if (!wanted && !before) return;
    log<<"Game state for scripts "<<(wanted?"on":"off")<<'\n';
    s.broken=false;
    s.link.request(wanted);
}

void on_frame() {
    auto &s=service();
    if (s.wanted.load(std::memory_order_relaxed)) s.link.on_frame(s.game.api,s.game.fields,&discover);
}

GameValues values() {
    auto &s=service();
    if (!s.wanted.load(std::memory_order_relaxed) || s.broken.load(std::memory_order_relaxed)) return {};
    std::lock_guard lock(s.guard);
    return s.sampled && GetTickCount64()-s.sampled<expiry?s.latest:GameValues{};
}

void report(std::ostream &log) {
    auto &s=service();
    if (!s.wanted.load(std::memory_order_relaxed)) return;
    const Service::Snapshot now{s.link.state.load(),values(),s.broken.load()};
    if (now==s.reported) return;
    s.reported=now;
    log<<"Game state "<<(now.broken?"stopped after repeated failures":engine::label(now.state));
    for (size_t i=0;i<gameValueNames.size();++i) log<<' '<<gameValueNames[i].substr(5)<<'='<<now.values[i];
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    else if (s.link.settled() && !s.lacking.empty()) log<<" partial="<<s.lacking;
    log<<std::endl;
}
}
