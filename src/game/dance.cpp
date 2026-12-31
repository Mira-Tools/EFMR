#include "dance.h"
#include "actor_rig.h"
#include "camera.h"
#include "camera_settings.h"
#include "dance_settings.h"
#include "game_state.h"
#include "world_tick.h"
#include "motion/clock.h"
#include "motion/music.h"
#include "motion/performance.h"
#include "motion/stage.h"
#include "script/scripts.h"
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>
#include <ostream>
#include <thread>

namespace ef::dance {
namespace {
using namespace il2cpp;
using motion::Transform;
enum class State { Idle, Pending, Connecting, Unavailable, Ready };
constexpr const char *labels[]={"off","waiting for Unity","starting","unavailable","active"};
// Metres per MMD unit, and the height of the head bone of the model most
// motions are made on. Camera work is measured against it.
constexpr float unit=.08f,headUnits=15.255f;
// Ignore walking right after the start: the key press may end a run.
constexpr float settleSeconds=.5f;
// The longest the clock waits for a soundtrack that is being opened.
constexpr double musicPatience=3;
constexpr const char *muteName="EFMR.Motion";

struct Bone {
    Transform game,written;
    bool valid{};
};
struct Dancer {
    actor::Rig rig;
    std::unique_ptr<motion::Retarget> map;
    size_t part{};
    motion::Place place;
    std::vector<motion::Placement> placed;
    std::vector<Bone> bones; // parallel to placed
};
struct Order {
    std::shared_ptr<const motion::Performance> start;
    int32_t index=-1;
    bool stop{};
    std::optional<bool> pause,loop;
    std::optional<double> seek;
};

struct Module {
    Binder b;
    actor::Engine actors;
    state::Reader scenes;
    Method<int32_t()> frameCount;
    Method<bool(Object)> idling;
    Method<void(Object,bool)> stopIdling;
    Method<Object(Object)> musicSystem;
    Method<void(Object,Object)> mute,unmute;
    Object audioManager{},tickInfo{},solverInfo{},clothInfo{},idleInfo{};
    // The originals behind the hooks, stored before each is enabled.
    void (*updateSolver)(Object,const void *){};
    void (*clothUpdate)(Object,const void *){};
    void (*playIdle)(Object,Object,const void *){};
    std::atomic<State> state{State::Idle};
    std::atomic<DWORD> mainThread{};
    std::atomic<bool> needed{};
    // Someone dances: the hooks have work.
    std::atomic<bool> live{};
    Probe tick{"CameraManager.TailLateTick"},solver{"BipedIK.UpdateSolver"},cloth{"ClothManager.ClothUpdate"};

    // Shared under guard.
    std::mutex guard;
    Settings published;
    std::vector<motion::Set> sets;
    std::vector<std::string> problems;
    uint32_t generation{};
    bool scanned{};
    Order order;
    Status status;
    std::atomic<uint32_t> ticket{},revision{};

    // Main thread only.
    Settings active;
    uint32_t applied{};
    std::shared_ptr<const motion::Performance> show;
    std::vector<Dancer> dancers;
    std::vector<motion::Pose> poses;
    motion::Clock clock;
    motion::Music music;
    bool musicAsked{};
    double musicWait{};
    float weight{},fade{},headScale=1;
    double running{};
    bool ending{},paused{},held{};
    int32_t frame=-1;
    int64_t last{};
    unsigned keys{};
    Weak muted{};
    int muteCheck{};

    std::atomic<uint64_t> starts{},stops{},writes{},failures{},skippedSolvers{},clothWrites{};
    std::atomic<const char *> lastStop{""};

    // Render thread only.
    std::filesystem::path base;
    Settings chosen;
    unsigned attempts{};
    uint64_t nextAttempt{},readyFrames{};
    struct Snapshot {
        State state=State::Idle;
        uint64_t starts{},stops{},failures{};
        uint32_t generation{};
        std::string problem;
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
bool on_main(const Module &s) {return s.mainThread.load(std::memory_order_relaxed)==GetCurrentThreadId();}
float smooth(float t) {return t*t*(3-2*t);}

void publish(Module &s,Status::Phase phase) {
    std::lock_guard lock(s.guard);
    s.status.phase=phase;
    s.status.time=s.clock.time;
    s.status.length=s.clock.length;
    s.status.loop=s.clock.loop;
}
void problem(Module &s,std::string text) {
    std::lock_guard lock(s.guard);
    s.status.phase=Status::Idle;
    s.status.problem=std::move(text);
}

// The game's own music pauses its place in the world under this name and
// resumes when the name is taken back from the same object.
void quiet_game(Module &s,bool quiet) {
    if (!s.mute || !s.unmute || !s.musicSystem) return;
    const auto held=s.muted?s.b.api.gchandle_get_target(s.muted):nullptr;
    const auto manager=quiet?s.b.read_static(s.audioManager):nullptr;
    const auto system=manager?s.musicSystem(manager):nullptr;
    if (held==system && (held || !s.muted)) return;
    const auto name=s.b.api.string_new(muteName);
    if (held) s.unmute(held,name);
    if (s.muted) s.b.api.gchandle_free(s.muted);
    s.muted=0;
    if (!system) return;
    s.mute(system,name);
    s.muted=s.b.gchandle_new(system,false);
}

// Hands every bone back where nothing else wrote since. The animator takes
// over with the next frame.
void leave(Module &s,Dancer &d) {
    if (s.actors.exists(s.b,d.rig)) {
        for (size_t i=0;i<d.bones.size();++i) {
            const auto &bone=d.bones[i];
            const auto t=d.rig.bones[size_t(d.placed[i].bone)];
            if (!bone.valid || !s.b.alive(t)) continue;
            const auto now=s.actors.local(t);
            if (camera::same_position(now.position,bone.written.position) && camera::same_rotation(now.rotation,bone.written.rotation))
                s.actors.place(t,bone.game);
        }
        s.actors.grow(s.b,d.rig,false);
    }
    s.actors.release(s.b,d.rig);
}
void finish(Module &s,const char *why) {
    if (!s.show) return;
    s.live=false;
    s.lastStop=why;
    s.stops.fetch_add(1,std::memory_order_relaxed);
    s.show.reset();
    s.music.stop();
    camera::stage(nullptr);
    s.clock={};
    // One dancer that cannot be restored must not keep the others.
    for (auto &d:s.dancers) try {leave(s,d);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
    s.dancers.clear();
    try {quiet_game(s,false);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
    publish(s,Status::Idle);
}
void end(Module &s,const char *why,float fade) {
    if (s.ending || !s.show) return;
    s.ending=true;
    s.fade=fade;
    s.lastStop=why;
}

bool begin(Module &s,std::shared_ptr<const motion::Performance> show,int32_t index) {
    finish(s,"replaced");
    std::string why;
    std::array<Object,4> squad{};
    const auto leader=s.actors.main();
    if (!leader || !s.actors.members(s.b,squad)) {problem(s,"no character in the world");return false;}
    std::vector<Object> cast{leader};
    // The other parts, or the same solo, go to the rest by slot.
    const bool shared=show->dancers.size()==1 && s.active.squad;
    if (show->dancers.size()>1 || shared)
        for (const auto member:squad) if (member && member!=leader && (shared || cast.size()<show->dancers.size())) cast.push_back(member);
    if (show->dancers.empty()) cast.resize(1);
    motion::Place center;
    float head=0;
    for (size_t i=0;i<cast.size();++i) {
        Dancer d;
        if (!s.actors.capture(s.b,cast[i],d.rig,why)) {
            if (!i) {problem(s,why);return false;}
            continue;
        }
        try {
            d.map=std::make_unique<motion::Retarget>(show->skeleton,d.rig.bind);
            const auto root=s.actors.pose(d.rig.root);
            const bool own=!i || shared;
            if (!i) {
                // A stage stays level on a slope.
                const auto ahead=camera::rotate(root.rotation,{0,0,1});
                center={root.position,camera::euler(0,std::atan2(ahead.x,ahead.z)*180/camera::pi,0)};
            }
            d.place=own?motion::Place{root.position,i?root.rotation:center.rotation}:center;
            d.part=shared?0:i;
            if (!i) for (const auto &bone:d.rig.bind)
                if (bone.name=="Bip001_Head" || bone.name=="Bip001 Head") head=bone.position.y*d.rig.size;
        } catch (const std::exception &e) {
            s.actors.release(s.b,d.rig);
            if (!i) {problem(s,e.what());return false;}
            continue;
        }
        if (show->dancers.empty()) {
            // A camera without a motion still needs its place.
            s.actors.release(s.b,d.rig);
            break;
        }
        if (s.idling && s.stopIdling && s.idling(d.rig.animation)) s.stopIdling(d.rig.animation,true);
        s.actors.grow(s.b,d.rig,true);
        s.dancers.push_back(std::move(d));
    }
    s.headScale=head>0?std::clamp(head/(headUnits*unit),.5f,2.f):1.f;
    s.show=std::move(show);
    s.poses.resize(s.show->dancers.size());
    if (s.dancers.empty()) {
        Dancer place;
        place.place=center;
        s.dancers.push_back(std::move(place));
    }
    s.clock.start(s.show->length,s.active.loop);
    s.musicAsked=s.ending=s.paused=s.held=false;
    s.musicWait=s.running=0;
    s.weight=0;
    s.fade=s.active.fade;
    s.frame=-1;
    s.last=0;
    s.muteCheck=0;
    {
        std::lock_guard lock(s.guard);
        s.status.current=index;
        s.status.problem.clear();
    }
    s.starts.fetch_add(1,std::memory_order_relaxed);
    s.live=true;
    return true;
}

double elapsed(Module &s) {
    LARGE_INTEGER now,frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const double dt=s.last?double(now.QuadPart-s.last)/double(frequency.QuadPart):0;
    s.last=now.QuadPart;
    return dt;
}

// The motion time the listener hears, or NaN. Opens the soundtrack once its
// first sample is due.
double listen(Module &s,double &dt) {
    constexpr double silent=std::numeric_limits<double>::quiet_NaN();
    const auto &set=s.show->set;
    if (!s.active.music || set.music.empty() || s.ending) return silent;
    if (!s.musicAsked) {
        const double at=s.clock.time+set.audioOffset;
        if (at<0) return silent;
        s.music.play(set.music,at,s.active.volume);
        s.musicAsked=true;
        s.musicWait=0;
    }
    const auto r=s.music.report();
    if (r.running) return r.position-set.audioOffset;
    // Dancing ahead of a soundtrack that is still opening would only make
    // the clock stand still later.
    if (r.error.empty() && !r.finished && (s.musicWait+=dt)<musicPatience) dt=0;
    return silent;
}

// Everything that depends on the time, once per frame, whichever hook comes
// first. May end the performance.
void advance(Module &s) {
    const auto frame=s.frameCount?s.frameCount():s.frame+1;
    if (frame==s.frame) return;
    s.frame=frame;
    double dt=std::min(elapsed(s),.25);
    s.running+=dt;
    const auto now=s.scenes.read(s.b);
    if (now.loading || now.video) return finish(s,"loading");
    if (now.cutscene || now.dialog) end(s,"story",.15f);
    if (now.fight && s.active.stopInFight) end(s,"fight",.15f);
    auto &lead=s.dancers[0];
    if (!s.show->dancers.empty()) {
        const auto there=[&](const Dancer &d) {return s.actors.exists(s.b,d.rig) && s.actors.shown(d.rig);};
        if (!there(lead)) return finish(s,"character gone");
        if (s.actors.main()!=lead.rig.entity) end(s,"another character",s.active.fade);
        if (s.active.stopOnMove && s.running>settleSeconds && s.actors.walking(lead.rig)) end(s,"moved",s.active.fade);
        for (size_t i=s.dancers.size();--i;) if (!there(s.dancers[i])) {
            leave(s,s.dancers[i]);
            s.dancers.erase(s.dancers.begin()+ptrdiff_t(i));
        }
    }
    // A stopped world holds the dance. The player's own pause does too.
    const bool hold=s.paused || now.timeScale<=.001f;
    if (hold!=s.held) {
        s.held=hold;
        s.music.pause(hold);
    }
    const float step=float(dt);
    if (s.ending) s.weight=s.fade>0?s.weight-step/s.fade:0;
    else if (s.weight<1) s.weight=s.fade>0?std::min(1.f,s.weight+step/s.fade):1;
    if (s.ending && s.weight<=0) return finish(s,s.lastStop);
    if (!hold && !s.ending) {
        const double heard=listen(s,dt);
        if (s.clock.advance(dt,heard)) {
            s.music.stop();
            s.musicAsked=false;
        }
        if (s.clock.finished) end(s,"finished",s.active.fade);
    }
    if (s.muteCheck--<=0) {
        quiet_game(s,s.active.music && !s.show->set.music.empty() && !s.ending);
        s.muteCheck=30;
    }
    const double at=s.clock.time*motion::frameRate;
    if (s.show->camera && s.active.camera && !s.ending) {
        const auto view=motion::sample(*s.show->camera,at);
        const auto pose=motion::to_world(view,lead.place,{unit,unit*s.headScale,unit*s.headScale*s.active.cameraDistance,
                                                         s.active.cameraHeight,s.active.cameraFov});
        camera::stage(&pose);
    } else camera::stage(nullptr);
    for (size_t i=0;i<s.poses.size();++i) s.show->dancers[i].solver->evaluate(at,s.poses[i]);
    const float w=smooth(std::clamp(s.weight,0.f,1.f));
    for (auto &d:s.dancers) {
        if (!d.map) continue;
        const auto root=s.actors.pose(d.rig.root);
        const camera::Quat back{-root.rotation.x,-root.rotation.y,-root.rotation.z,root.rotation.w};
        const Transform stage{camera::rotate(back,d.place.position-root.position)*(1/d.rig.size),camera::normalize(back*d.place.rotation)};
        d.map->apply(s.poses[d.part],d.placed,stage);
        d.bones.resize(d.placed.size());
        for (size_t i=0;i<d.placed.size();++i) {
            auto &bone=d.bones[i];
            Transform want{d.placed[i].position,d.placed[i].rotation};
            if (w<1 || !bone.valid) {
                // What the animator wrote this frame. A bone it leaves alone
                // still holds this module's last value instead.
                const auto live=s.actors.local(d.rig.bones[size_t(d.placed[i].bone)]);
                if (!bone.valid || !camera::same_position(live.position,bone.written.position) ||
                    !camera::same_rotation(live.rotation,bone.written.rotation)) bone.game=live;
                want.position=bone.game.position+(want.position-bone.game.position)*w;
                want.rotation=camera::slerp(bone.game.rotation,want.rotation,w);
            }
            bone.written=want;
            bone.valid=true;
        }
    }
    publish(s,s.paused?Status::Paused:Status::Playing);
}
void write(Module &s,const Dancer &d) {
    if (!d.map) return;
    for (size_t i=0;i<d.bones.size();++i) s.actors.place(d.rig.bones[size_t(d.placed[i].bone)],d.bones[i].written);
    s.writes.fetch_add(1,std::memory_order_relaxed);
}
// A managed exception must not unwind into the game's caller. One failure
// ends the performance: the next frame would only fail again.
template<class F> void guarded(Module &s,F work) {
    try {work();}
    catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        finish(s,"failed");
    }
}

void obey(Module &s) {
    Order order;
    {
        std::lock_guard lock(s.guard);
        std::swap(order,s.order);
    }
    if (order.start) begin(s,std::move(order.start),order.index);
    if (!s.show) return;
    if (order.stop) end(s,"stopped",s.active.fade);
    if (order.pause) s.paused=*order.pause;
    if (order.loop) s.clock.loop=*order.loop;
    if (order.seek) {
        s.clock.seek(*order.seek);
        s.music.stop();
        s.musicAsked=false;
    }
}
bool focused() {
    DWORD owner{};
    if (const auto window=GetForegroundWindow()) GetWindowThreadProcessId(window,&owner);
    return owner==GetCurrentProcessId();
}
void shortcuts(Module &s) {
    unsigned now{};
    if (std::any_of(s.active.keys.begin(),s.active.keys.end(),[](int k) {return k!=0;}) && focused())
        for (unsigned k=0;k<KeyCount;++k) if (s.active.keys[k] && (GetAsyncKeyState(s.active.keys[k])&0x8000)) now|=1u<<k;
    const unsigned pressed=now&~s.keys;
    s.keys=now;
    if (!pressed) return;
    int32_t current,count;
    {
        std::lock_guard lock(s.guard);
        current=std::max(s.status.current,0);
        count=int32_t(s.sets.size());
    }
    if (pressed&1u<<Pause) pause(!s.paused);
    if (!count) return;
    if (pressed&1u<<Toggle) {
        if (s.show && !s.ending) stop();
        else play(uint32_t(std::min(current,count-1)));
    } else if (pressed&(1u<<Next|1u<<Previous))
        play(uint32_t((current+(pressed&1u<<Next?1:count-1))%count));
}

// After the game's own late tick, before the camera and before cloth.
void tick(void *,float) {
    auto &s=mod();
    s.tick.hit();
    if (!on_main(s)) return;
    guarded(s,[&] {
        if (const auto revision=s.revision.load(std::memory_order_acquire);revision!=s.applied) {
            std::lock_guard lock(s.guard);
            s.active=s.published;
            s.applied=revision;
            s.music.volume(s.active.volume);
        }
        shortcuts(s);
        obey(s);
        if (!s.show) return;
        advance(s);
        for (const auto &d:s.dancers) write(s,d);
    });
}
// Foot placement, hand targets and look-at of a dancer are left out: they
// would bend the pose towards what the game had planned.
void update_solver(Object self,const void *method) {
    auto &s=mod();
    s.solver.hit();
    if (s.live.load(std::memory_order_relaxed) && on_main(s)) {
        bool ours{};
        guarded(s,[&] {
            const auto mine=[&](const Dancer &d) {return d.map && d.rig.solver==self;};
            if (std::none_of(s.dancers.begin(),s.dancers.end(),mine)) return;
            advance(s);
            const auto it=std::find_if(s.dancers.begin(),s.dancers.end(),mine);
            if (it==s.dancers.end()) return;
            write(s,*it);
            ours=true;
        });
        if (ours) {
            s.skippedSolvers.fetch_add(1,std::memory_order_relaxed);
            return;
        }
    }
    s.updateSolver(self,method);
}
void cloth_update(Object self,const void *method) {
    auto &s=mod();
    s.cloth.hit();
    if (s.live.load(std::memory_order_relaxed) && on_main(s))
        guarded(s,[&] {
            for (const auto &d:s.dancers) if (!d.bones.empty()) write(s,d);
            s.clothWrites.fetch_add(1,std::memory_order_relaxed);
        });
    s.clothUpdate(self,method);
}
// The game's idle performance would bring props and effects into the dance.
void play_idle(Object self,Object id,const void *method) {
    auto &s=mod();
    if (s.live.load(std::memory_order_relaxed) && on_main(s))
        for (const auto &d:s.dancers) if (d.rig.animation==self) return;
    s.playIdle(self,id,method);
}

template<class F> bool hook(Module &s,Object info,F detour,F &original,Probe *probe,const char *name) {
    const auto target=entry(info,s.b.game);
    void *next{};
    if (!target || MH_CreateHook(target,reinterpret_cast<void *>(detour),&next)!=MH_OK) {
        Binder::add(s.b.note,std::string(name)+" hook");
        return false;
    }
    original=reinterpret_cast<F>(next);
    if (MH_EnableHook(target)!=MH_OK) {
        MH_RemoveHook(target);
        original=nullptr;
        Binder::add(s.b.note,std::string(name)+" hook");
        return false;
    }
    if (probe) probe->hooked.store(true,std::memory_order_release);
    return true;
}

State connect(Module &s) {
    const auto game=GetModuleHandleW(L"GameAssembly.dll");
    if (!game) return State::Pending;
    auto &b=s.b;
    if (!b.open(game)) return State::Unavailable;
    const auto domain=b.api.domain_get();
    if (!domain) return State::Pending;
    const auto thread=b.api.thread_attach(domain);
    if (!thread) return State::Unavailable;
    const bool scanned=b.scan(domain);
    if (scanned) {
        s.actors.bind(b);
        s.scenes.bind(b);
        const auto animation=b.type("Beyond.Gameplay.View","CharacterAnimationComponent");
        const auto system=b.type("Beyond.Gameplay.Audio","AudioMusicSystem"),audio=b.type("Beyond.Gameplay.Audio","AudioManager");
        b.want(s.frameCount,b.type("UnityEngine","Time"),"Time","get_frameCount",Int32,{},true);
        b.want(s.idling,animation,"CharacterAnimationComponent","IsPlayingSpIdlePerform",Boolean,{});
        b.want(s.stopIdling,animation,"CharacterAnimationComponent","ForceStopSpIdlePerform",Void,{{Boolean}});
        b.want(s.musicSystem,audio,"AudioManager","get_music",Class,{});
        b.want(s.mute,system,"AudioMusicSystem","MuteMusic",Void,{{String}});
        b.want(s.unmute,system,"AudioMusicSystem","UnmuteMusic",Void,{{String}});
        s.audioManager=b.statics(b.type("Beyond.Gameplay","GameInstance"),"GameInstance","audioManager",b.note);
        const auto lookup=[&](Object &slot,Object klass,const char *name,std::initializer_list<Param> params,std::string &list) {
            slot=klass?find(b.api,klass,name,Void,params):nullptr;
            if (!slot) Binder::add(list,name);
        };
        lookup(s.tickInfo,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",{{Float}},b.missing);
        lookup(s.solverInfo,b.type("RootMotion.FinalIK","BipedIK"),"UpdateSolver",{},b.note);
        lookup(s.clothInfo,b.type("BeyondDynamicBone","ClothManager"),"ClothUpdate",{},b.note);
        lookup(s.idleInfo,animation,"_DoPlaySpIdlePerform",{{String}},b.note);
    }
    b.api.thread_detach(thread);
    if (!scanned) return State::Pending;
    if (!b.missing.empty()) return State::Unavailable;
    const auto main=game_thread();
    if (!main) return State::Pending;
    s.mainThread.store(main);
    if (s.solverInfo && !s.updateSolver) hook(s,s.solverInfo,&update_solver,s.updateSolver,&s.solver,"UpdateSolver");
    if (s.clothInfo && !s.clothUpdate) hook(s,s.clothInfo,&cloth_update,s.clothUpdate,&s.cloth,"ClothUpdate");
    if (s.idleInfo && !s.playIdle) hook(s,s.idleInfo,&play_idle,s.playIdle,nullptr,"_DoPlaySpIdlePerform");
    if (!world::attach(entry(s.tickInfo,game),world::Dance,&tick)) {
        b.missing="TailLateTick hook";
        return State::Unavailable;
    }
    s.tick.hooked.store(true,std::memory_order_release);
    return State::Ready;
}
void request(Module &s) {
    s.needed=true;
    if (auto state=s.state.load();state==State::Idle || state==State::Unavailable) {
        s.attempts=0;
        s.nextAttempt=0;
        s.state.store(State::Pending);
    }
}
void claim(Settings &s,Key key,const Scripts &scripts,std::ostream &log) {
    if (!s.keys[key]) return;
    const auto &name=s.names[key];
    const auto &o=scripts.options();
    const auto &view=camera::published_settings();
    const bool taken=o.reloadKey==name || scripts.uses_single_key(name) || o.hudKey==name || o.modsKey==name || o.outlineKey==name ||
        o.captureKey==name || o.skipKey==name || (view.present && view.enabled && std::count(view.keys.begin(),view.keys.end(),s.keys[key]));
    log<<"Motion "<<keyNames[key]<<(taken?" conflict key=":" key=")<<name<<'\n';
    if (taken) s.keys[key]=0;
}
}

void configure(const std::filesystem::path &base,const Scripts &scripts,std::ostream &log) {
    auto &s=mod();
    s.base=base;
    auto next=read_settings(base,s.chosen);
    if (!next.valid) log<<"Motion settings unrecognised, keeping previous selection\n";
    s.chosen=next;
    for (unsigned k=0;k<KeyCount;++k) claim(next,Key(k),scripts,log);
    bool bound{};
    for (const int key:next.keys) bound|=key!=0;
    {
        std::lock_guard lock(s.guard);
        s.published=next;
    }
    s.revision.fetch_add(1,std::memory_order_release);
    // Folders are read in the background, again on every F10. The indices
    // keep their meaning until the new list replaces the old one at once.
    std::error_code error;
    if (!next.enabled || !std::filesystem::is_directory(base/std::filesystem::path(std::u8string(next.folder.begin(),next.folder.end())),error)) {
        std::lock_guard lock(s.guard);
        s.scanned=true;
        if (!s.sets.empty()) {s.sets.clear();++s.generation;}
        return;
    }
    std::thread([&s,root=base/std::filesystem::path(std::u8string(next.folder.begin(),next.folder.end()))] {
        std::vector<std::string> problems;
        std::vector<motion::Set> sets;
        try {sets=motion::read_library(root,problems);} catch (const std::exception &e) {problems.push_back(e.what());}
        std::lock_guard lock(s.guard);
        s.sets=std::move(sets);
        s.problems=std::move(problems);
        s.scanned=true;
        ++s.generation;
    }).detach();
    if (bound) request(s);
}

// Only configure writes it, on the same thread.
const Settings &published_settings() {return mod().published;}

std::vector<Listed> library(uint32_t &generation) {
    auto &s=mod();
    std::lock_guard lock(s.guard);
    generation=s.generation;
    std::vector<Listed> out;
    for (const auto &set:s.sets)
        out.push_back({set.id,set.name,uint32_t(set.motions.size()),!set.camera.empty(),!set.music.empty()});
    return out;
}
Status status() {
    auto &s=mod();
    std::lock_guard lock(s.guard);
    return s.status;
}
bool play(uint32_t index) {
    auto &s=mod();
    motion::Set set;
    const auto ticket=++s.ticket;
    {
        std::lock_guard lock(s.guard);
        if (index>=s.sets.size()) return false;
        set=s.sets[index];
        s.order={};
        s.status.phase=Status::Loading;
        s.status.current=int32_t(index);
        s.status.problem.clear();
    }
    request(s);
    std::thread([&s,ticket,index,set=std::move(set)] {
        std::shared_ptr<const motion::Performance> show;
        std::string why;
        try {show=motion::load_performance(set);} catch (const std::exception &e) {why=e.what();}
        std::lock_guard lock(s.guard);
        if (s.ticket.load()!=ticket) return;
        if (!show) {
            s.status.phase=Status::Idle;
            s.status.problem=why;
            return;
        }
        s.order.start=std::move(show);
        s.order.index=int32_t(index);
    }).detach();
    return true;
}
void stop() {
    auto &s=mod();
    ++s.ticket;
    std::lock_guard lock(s.guard);
    s.order={};
    s.order.stop=true;
    if (s.status.phase==Status::Loading) s.status.phase=Status::Idle;
}
void pause(bool paused) {auto &s=mod();std::lock_guard lock(s.guard);s.order.pause=paused;}
void seek(double seconds) {auto &s=mod();std::lock_guard lock(s.guard);s.order.seek=seconds;}
void loop(bool on) {auto &s=mod();std::lock_guard lock(s.guard);s.order.loop=on;}

void on_frame(std::ostream &) {
    auto &s=mod();
    const auto state=s.state.load();
    if (state==State::Ready) ++s.readyFrames;
    if (state!=State::Pending || !s.needed.load()) return;
    const auto now=GetTickCount64();
    if (!s.nextAttempt) {s.nextAttempt=now+(s.attempts?1000:200);return;}
    if (now<s.nextAttempt) return;
    if (s.attempts==8) {s.state.store(State::Unavailable);return;}
    s.nextAttempt=now+(1000ull<<std::min(s.attempts++,5u));
    s.state.store(State::Connecting);
    try {
        std::thread([&s] {
            try {s.state.store(connect(s));}
            catch (...) {s.state.store(State::Unavailable);}
        }).detach();
    } catch (...) {s.state.store(State::Unavailable);}
}

void report(std::ostream &log) {
    auto &s=mod();
    Module::Snapshot now{s.state.load(),s.starts.load(),s.stops.load(),s.failures.load()};
    std::vector<std::string> problems;
    size_t sets{};
    {
        std::lock_guard lock(s.guard);
        now.generation=s.generation;
        now.problem=s.status.problem;
        sets=s.sets.size();
        std::swap(problems,s.problems);
    }
    for (const auto &p:problems) log<<"Motion set left out: "<<p<<'\n';
    if (now==s.reported) return;
    s.reported=now;
    log<<"Motion "<<labels[unsigned(now.state)]<<" sets="<<sets<<" starts="<<now.starts<<" stops="<<now.stops
       <<" lastStop="<<s.lastStop.load()<<" writes="<<s.writes.load()<<" solversSkipped="<<s.skippedSolvers.load()
       <<" clothWrites="<<s.clothWrites.load()<<" failures="<<now.failures;
    if (!now.problem.empty()) log<<" problem=\""<<now.problem<<'"';
    // Written by the connecting thread before it publishes the state.
    if (now.state==State::Unavailable && !s.b.missing.empty()) log<<" missing="<<s.b.missing;
    if ((now.state==State::Ready || now.state==State::Unavailable) && !s.b.note.empty()) log<<" ("<<s.b.note<<')';
    log<<std::endl;
}
}
