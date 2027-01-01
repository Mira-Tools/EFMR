#include "sounds.h"
#include "actor_rig.h"
#include "engine_link.h"
#include "world_tick.h"
#include "motion/sound.h"
#include "script/scripts.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>
#include <mutex>
#include <ostream>
#include <random>

namespace ef::sounds {
namespace {
using namespace il2cpp;
using engine::Call;
// How long a spatial start waits for the world to say where it is.
constexpr double patience=.1;
// Ticks between looks for the character and reads of the volumes.
constexpr int searchTicks=30,longestSearch=600,volumeTicks=60;
constexpr double forever=std::numeric_limits<double>::infinity();

double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
bool focused() {
    DWORD owner{};
    if (const auto window=GetForegroundWindow()) GetWindowThreadProcessId(window,&owner);
    return owner==GetCurrentProcessId();
}
struct Start {motion::Cue cue;std::filesystem::path file;double since{};};
struct Module {
    motion::Sounds player;
    engine::Live game;
    engine::Link link;
    actor::Engine actors;
    Call<Object()> camera;
    Call<Object(Object)> transform;
    Call<float()> volumes[4]; // all, effects, voices, music
    Call<bool()> suspend;
    // What goes on without it. Written by the connecting thread before it
    // publishes the state.
    std::string note;
    std::atomic<bool> sounding{};   // the listener has work

    // Shared under guard.
    std::mutex guard;
    std::shared_ptr<const std::vector<ScriptSound>> declared=std::make_shared<std::vector<ScriptSound>>();
    std::vector<double> until;      // per sound, when its last voice ends
    std::vector<Start> starts;      // spatial ones, until they are placed
    uint32_t generation{};
    std::array<float,4> levels{-1,-1,-1,-1};

    // Main thread only.
    struct Source {Weak bone{};Object leader{};int wait{},pause=searchTicks;};
    std::vector<Source> sources;
    uint32_t placed{};
    int volumeWait{};

    // Render thread only.
    std::vector<ScriptSound> rules;
    std::vector<SoundTurn> turns;
    std::minstd_rand chance{std::random_device{}()};
    bool hidden{};
    std::atomic<uint64_t> failures{};
    struct Snapshot {
        int state{};
        size_t rules{};
        uint64_t started{},failed{},failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
std::atomic<Module *> made{};

void forget(Module &s) {
    for (auto &o:s.sources) if (o.bone) s.game.api.gchandle_free(o.bone);
    s.sources.clear();
}
// A bone of the character a sound belongs to, or of the one in control.
Object seek(Module &s,const ScriptSound &rule,Object leader) {
    const std::string_view bone=rule.bone.empty()?"Bip001_Spine1":std::string_view(rule.bone);
    if (const auto t=s.actors.find(s.game,leader,rule.model,bone)) return t;
    std::array<Object,4> squad{};
    if (!rule.model.empty() && s.actors.members(s.game,squad))
        for (const auto member:squad) if (member && member!=leader)
            if (const auto t=s.actors.find(s.game,member,rule.model,bone)) return t;
    return nullptr;
}
Object follow(Module &s,Module::Source &o,const ScriptSound &rule) {
    const auto leader=s.actors.main();
    const auto bone=o.bone?s.game.api.gchandle_get_target(o.bone):nullptr;
    if (s.game.alive(bone) && (o.leader==leader || !rule.model.empty())) return bone;
    // A look goes through the whole skeleton. Take longer between them
    // while nobody has the bone.
    if (o.leader==leader && o.wait-->0) return nullptr;
    if (o.leader!=leader) o.pause=searchTicks;
    o.leader=leader;
    o.wait=o.pause;
    o.pause=std::min(o.pause*2,longestSearch);
    const auto next=seek(s,rule,leader);
    if (o.bone) s.game.api.gchandle_free(o.bone);
    o.bone=next?s.game.keep(next,false):0;
    if (next) {o.wait=0;o.pause=searchTicks;}
    return next;
}
void read_volumes(Module &s) {
    std::array<float,4> now{1,1,1,1};
    for (size_t i=0;i<now.size();++i) if (s.volumes[i]) {
        // The scale has not been seen in the game: a ratio or a percentage.
        const float v=s.volumes[i]();
        now[i]=std::clamp(v>1?v/100:v,0.f,1.f);
    }
    if (s.suspend && s.suspend() && !focused()) now[0]=0;
    {
        std::lock_guard lock(s.guard);
        if (now==s.levels) return;
        s.levels=now;
    }
    s.player.levels({now[0]*now[1],now[0]*now[2],now[0]*now[3]});
}
void place(Module &s) {
    std::vector<Start> starts;
    std::shared_ptr<const std::vector<ScriptSound>> rules;
    std::vector<uint32_t> live;
    {
        std::lock_guard lock(s.guard);
        rules=s.declared;
        if (s.placed!=s.generation) {
            forget(s);
            s.sources.resize(rules->size());
            s.placed=s.generation;
        }
        const auto now=seconds();
        bool any=false;
        for (size_t i=0;i<rules->size();++i) if (s.until[i]>now) {
            any=true;
            if ((*rules)[i].spatial) live.push_back(uint32_t(i));
        }
        starts.swap(s.starts);
        if (!any && starts.empty()) s.sounding.store(false,std::memory_order_relaxed);
    }
    if (s.volumeWait--<=0) {
        read_volumes(s);
        s.volumeWait=volumeTicks;
    }
    if (live.empty() && starts.empty()) return;
    const auto view=s.camera?s.camera():nullptr;
    const auto eye=view?s.transform(view):nullptr;
    const auto ear=eye?s.actors.pose(eye):motion::Transform{};
    for (const auto index:live) {
        const auto &rule=(*rules)[index];
        motion::Gains gains;
        if (const auto bone=follow(s,s.sources[index],rule);bone && eye) {
            const auto at=s.actors.pose(bone).position-ear.position;
            const auto &q=ear.rotation;
            const auto local=camera::rotate({-q.x,-q.y,-q.z,q.w},at);
            gains=motion::hear({local.x,local.y,local.z},rule.closest,rule.farthest);
        }
        s.player.place(index,gains.left,gains.right);
        for (auto &start:starts) if (start.cue.key==index) {
            start.cue.left=gains.left;
            start.cue.right=gains.right;
        }
    }
    for (const auto &start:starts) s.player.play(start.cue,start.file);
}
void tick(void *,float) {
    auto &s=mod();
    if (!s.sounding.load(std::memory_order_relaxed) || !s.link.on_main()) return;
    // A managed exception must not unwind into the game's caller.
    try {place(s);}
    catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}

bool discover(engine::Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    s.actors.bind(b);
    b.call(s.camera,b.type("UnityEngine","Camera"),"get_main",Class,{},true);
    b.call(s.transform,b.type("UnityEngine","Component"),"get_transform",Class,{});
    {
        const engine::Binder::Part part(b);
        const auto settings=b.type("Beyond","GameSetting");
        b.call(s.volumes[0],settings,"get_audioGlobalVolume",Float,{},true);
        b.call(s.volumes[1],settings,"get_audioSfxVolume",Float,{},true);
        b.call(s.volumes[2],settings,"get_audioVoiceVolume",Float,{},true);
        b.call(s.volumes[3],settings,"get_audioMusicVolume",Float,{},true);
        b.call(s.suspend,settings,"get_audioSuspendUnfocused",Boolean,{},true);
    }
    engine::Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (b.missing->empty() && !world::attach(reinterpret_cast<void *>(late.fn),world::Sounds,&tick)) b.lack("TailLateTick hook");
    return b.missing->empty();
}
}

void configure(const Scripts &scripts,std::ostream &log) {
    const auto next=scripts.sounds();
    if (next.empty() && !made.load()) return;
    auto &s=mod();
    made.store(&s);
    if (!std::equal(next.begin(),next.end(),s.rules.begin(),s.rules.end())) {
        s.player.stop();
        s.rules.assign(next.begin(),next.end());
        s.turns.assign(next.size(),{});
        std::lock_guard lock(s.guard);
        s.declared=std::make_shared<std::vector<ScriptSound>>(s.rules);
        s.until.assign(next.size(),0);
        s.starts.clear();
        ++s.generation;
        log<<"Sounds declared="<<next.size()<<'\n';
    }
    std::vector<std::filesystem::path> files;
    for (const auto &rule:s.rules) for (const auto &file:rule.files)
        if (std::find(files.begin(),files.end(),file)==files.end()) files.push_back(file);
    // The files may have changed with the scripts.
    s.player.preload(std::move(files));
    s.link.request(!s.rules.empty());
}
void publish(Scripts &scripts,bool hidden) {
    auto *m=made.load();
    if (!m) return;
    auto &s=*m;
    if (hidden!=s.hidden) {
        s.hidden=hidden;
        if (hidden) {
            s.player.stop();
            std::lock_guard lock(s.guard);
            s.starts.clear();
            std::fill(s.until.begin(),s.until.end(),0.);
        }
    }
    const auto now=seconds();
    for (const auto &event:scripts.take_sounds()) {
        if (hidden || event.sound>=s.rules.size()) continue;
        const auto &rule=s.rules[event.sound];
        if (event.stop) {
            s.player.stop(event.sound);
            std::lock_guard lock(s.guard);
            std::erase_if(s.starts,[&](const Start &start) {return start.cue.key==event.sound;});
            s.until[event.sound]=std::min(s.until[event.sound],now+rule.fade);
            continue;
        }
        const auto choice=s.turns[event.sound].take(rule,now,uint32_t(s.chance()));
        if (!choice) continue;
        // A second start of a loop begins it anew.
        if (rule.loop) s.player.stop(event.sound);
        const motion::Cue cue{event.sound,uint8_t(rule.bus),rule.volume,choice->pitch,rule.fade,rule.loop,rule.duck};
        const auto &file=rule.files[choice->file];
        {
            std::lock_guard lock(s.guard);
            s.until[event.sound]=rule.loop?forever:std::max(s.until[event.sound],now+motion::longestClip/choice->pitch+1);
            if (rule.spatial && s.link.ready()) s.starts.push_back({cue,file,now});
        }
        s.sounding.store(true,std::memory_order_relaxed);
        if (!rule.spatial || !s.link.ready()) s.player.play(cue,file);
    }
    // A menu or a loading screen stops the world. Its sounds go on.
    std::vector<Start> late;
    {
        std::lock_guard lock(s.guard);
        for (const auto &start:s.starts) if (now-start.since>patience) late.push_back(start);
        if (!late.empty()) s.starts.clear();
    }
    for (const auto &start:late) s.player.play(start.cue,start.file);
}
void on_frame() {
    if (auto *s=made.load()) s->link.on_frame(s->game.api,s->game.fields,&discover);
}
void report(std::ostream &log) {
    auto *m=made.load();
    if (!m) return;
    auto &s=*m;
    const auto player=s.player.report();
    for (const auto &p:player.problems) log<<"Sound left out: "<<p<<'\n';
    const Module::Snapshot now{s.link.state.load(),s.rules.size(),player.started,player.failed,s.failures.load()};
    if (now==s.reported) return;
    s.reported=now;
    std::array<float,4> levels;
    {
        std::lock_guard lock(s.guard);
        levels=s.levels;
    }
    log<<"Sounds "<<engine::label(now.state)<<" declared="<<now.rules<<" started="<<now.started<<" playing="<<player.playing
       <<" memoryKB="<<player.bytes/1024<<" thread="<<player.thread<<" failed="<<now.failed<<" failures="<<now.failures;
    if (levels[0]>=0) log<<" volumes="<<levels[0]<<','<<levels[1]<<','<<levels[2]<<','<<levels[3];
    if (s.link.settled()) {
        if (!s.link.missing.empty()) log<<" missing="<<s.link.missing;
        if (!s.note.empty()) log<<" ("<<s.note<<')';
    }
    log<<std::endl;
}
float duck() {
    const auto *s=made.load();
    return s?s->player.duck():1.f;
}
}
