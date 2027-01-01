#include "login.h"
#include "understudy.h"
#include "world_tick.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <ostream>

namespace ef::login {
namespace {
using namespace il2cpp;
struct Module {
    engine::Live game;
    engine::Link link;
    std::string note;
    std::atomic<bool> wanted{},asked{};

    // Shared under guard.
    std::mutex guard;
    Settings published;
    Understudy::Facts facts;
    Understudy::Choice choice;
    Understudy::Counts counts;
    stand_ins::Troupe::Counts copies;
    uint64_t loads{},released{};
    std::atomic<uint64_t> revision{};

    // Main thread only.
    Understudy understudy;
    Settings wish;
    uint64_t taken{};
    engine::Notes notes;

    // Render thread only.
    Settings chosen;
    std::string reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
std::atomic<Module *> made{};

void tick(void *,float) {
    auto &s=mod();
    if (!s.wanted.load(std::memory_order_relaxed) || !s.link.on_main()) return;
    auto &u=s.understudy;
    if (const auto r=s.revision.load(std::memory_order_acquire);r!=s.taken) {
        std::lock_guard lock(s.guard);
        s.wish=s.published;
        s.taken=r;
    }
    const double now=std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    // It keeps the exceptions of the game to itself.
    u.tick(s.game,s.wish,s.taken,now,s.asked.exchange(false,std::memory_order_relaxed));
    if (!s.wish.active() && u.idle()) s.wanted.store(false,std::memory_order_relaxed);
    // Only this thread writes them, so they can be compared without the lock.
    if (u.facts==s.facts && u.counts==s.counts && u.troupe.counts.released==s.copies.released && u.repertoire.released==s.released) return;
    std::lock_guard lock(s.guard);
    if (u.facts.choices!=s.facts.choices) s.choice=u.choice;
    s.facts=u.facts;
    s.counts=u.counts;
    s.copies=u.troupe.counts;
    s.loads=u.repertoire.loads;
    s.released=u.repertoire.released;
}
bool discover(engine::Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    s.understudy.note=[&s](std::string line) {s.notes.add("Title screen: "+std::move(line));};
    s.understudy.bind(b);
    engine::Call<void(Object,float)> late;
    engine::Call<void(Object)> frame;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    b.call(frame,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    // There is no world yet whose tick could be followed, so this runs in
    // every frame of the program.
    if (b.missing->empty() && !(world::attach(reinterpret_cast<void *>(late.fn),world::Login,&tick) &&
                                world::attach_paused(reinterpret_cast<void *>(frame.fn),world::Login))) b.lack("LateUpdate hook");
    return b.missing->empty();
}
std::string_view state_of(const Module &s,const Understudy::Facts &facts) {
    if (!s.chosen.active()) return "off";
    switch (s.link.state.load()) {
    case engine::Link::Ready:return phase_name(facts.phase);
    case engine::Link::Unavailable:return "unavailable";
    default:return "connecting";
    }
}
}

void configure(const std::filesystem::path &base,std::ostream &log) {
    auto *m=made.load();
    auto next=read_settings(base,m?m->chosen:Settings{});
    if (!next.valid) log<<"Title screen settings unrecognised, keeping previous selection\n";
    if (!m && !next.active()) return;
    auto &s=mod();
    made.store(&s);
    s.chosen=std::move(next);
    {
        std::lock_guard lock(s.guard);
        s.published=s.chosen;
        // The mark belongs to the file, not to the choice.
        s.published.valid=true;
    }
    s.revision.fetch_add(1,std::memory_order_release);
    s.wanted.store(true,std::memory_order_relaxed);
    if (s.chosen.active() || !s.link.ready()) s.link.request(s.chosen.active());
}
void on_frame() {
    if (auto *s=made.load()) s->link.on_frame(s->game.api,s->game.fields,&discover);
}
Status status() {
    auto *m=made.load();
    if (!m) return {"off"};
    auto &s=*m;
    Status out;
    std::lock_guard lock(s.guard);
    const auto &f=s.facts;
    out.state=state_of(s,f);
    out.wanted=s.chosen.character;
    out.wantedMotion=s.chosen.motion;
    out.character=f.character;
    out.motion=f.motion;
    out.automatic=f.automatic;
    out.problem=f.problem;
    out.characters=s.choice.characters;
    out.motions=s.choice.motions;
    out.motionsOf=s.choice.motionsOf;
    if (s.chosen.active()) s.asked.store(true,std::memory_order_relaxed);
    return out;
}
void report(std::ostream &log) {
    auto *m=made.load();
    if (!m) return;
    auto &s=*m;
    s.notes.write(log);
    std::string line;
    {
        std::lock_guard lock(s.guard);
        const auto &f=s.facts;
        const auto number=[&](const char *name,uint64_t n) {line+=std::string(" ")+name+'='+std::to_string(n);};
        line="Title screen "+std::string(state_of(s,f));
        line+=" character="+(s.chosen.character.empty()?std::string("none"):s.chosen.character);
        if (!f.motion.empty()) line+=" motion="+f.motion;
        else if (f.phase==Understudy::Shown) line+=" motion=controller";
        number("characters",s.choice.characters.size());
        number("shown",s.counts.shown);
        number("hidden",s.counts.hidden);
        number("restored",s.counts.restored);
        number("loaded",s.copies.loads+s.loads);
        number("released",s.copies.released+s.released);
        number("copied",s.copies.copies);
        number("destroyed",s.copies.destroyed);
        number("failures",s.counts.failures+s.copies.failures);
        if (!f.problem.empty()) line+=" problem=\""+f.problem+'"';
    }
    if (s.link.settled()) {
        if (!s.link.missing.empty()) line+=" missing="+s.link.missing;
        if (!s.note.empty()) line+=" ("+s.note+')';
    }
    if (line==s.reported) return;
    s.reported=line;
    log<<line<<std::endl;
}
}
