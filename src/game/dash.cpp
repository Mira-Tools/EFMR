#include "dash.h"
#include "actor_rig.h"
#include "bone_rules.h"
#include "cloth.h"
#include "dance.h"
#include "dash_companions.h"
#include "game_state.h"
#include "motion/chain.h"
#include "motion/loop.h"
#include "world_tick.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <ostream>

namespace ef::dash {
namespace {
using namespace il2cpp;
using engine::Binder;
using engine::Call;
using engine::field;
// Frames of a take lie this far apart at least.
constexpr float spacing=1/61.f;
// A dash is taken from its beginning or not at all.
constexpr float freshness=.3f;
constexpr float seamSeconds=.3f;
// Joints further apart than this on average make no loop.
constexpr float widest=.6f;
constexpr unsigned failureLimit=30,lookInterval=60;
constexpr size_t maxNodes=4096;
// InterruptReason.SpDashEnd, by which the game ends its own performance.
constexpr int32_t ordinaryEnd=12;

// UnityEngine.AnimatorStateInfo.
struct StateInfo {
    int32_t name,path,fullPath;
    float time,length,speed,multiplier;
    int32_t tag,loop,rest[4];
};
static_assert(sizeof(StateInfo)==52);

struct Calls {
    Call<Object(Object)> animation,movement,gait,ability,model,extra; // of an entity, and of its parts
    Call<bool(Object)> alive,moving,skill,stunned,attacked;
    Call<int32_t(Object)> mode;
    Call<bool(Object)> dashing,playing;     // the animation's own dash performance, any performance
    Call<bool(Object,int32_t)> animating;
    Call<StateInfo(Object,int32_t)> current,next;
    Call<Object()> controller;
    Call<bool(Object)> sprinting;
    Call<float(Object)> most;
    Call<Object(Object)> gameObject,parent,name;
    Call<bool(Object)> active;
    Call<int32_t(Object)> childCount;
    Call<Object(Object,int32_t)> child;
    Object left{},right{},plainLeft{},plainRight{},sprint{}; // static hashes of states
};
struct Offsets {
    size_t request=SIZE_MAX,pressed=SIZE_MAX,stick=SIZE_MAX,attackedTimer=SIZE_MAX,energy=SIZE_MAX,exhausted=SIZE_MAX,since=SIZE_MAX;
    size_t special=SIZE_MAX,kind=SIZE_MAX,config=SIZE_MAX,dashes=SIZE_MAX,commands=SIZE_MAX,leaving=SIZE_MAX,reason=SIZE_MAX;
};

struct Body {
    Object entity{},animation{},animator{},root{},object{};
    std::string character;
    // The bones that the dash may move, parents first. Faces and what cloth
    // moves stay with the game.
    std::vector<Object> nodes,seats;
    std::vector<int> parents,joints;
    std::vector<char> limbs; // belongs to the skeleton that every character has
    std::vector<Weak> handles;
};
struct Kept {float length{};motion::Loop loop;};
// What the animator plays on its base layer.
struct Playing {
    Facts::Motion now=Facts::Nothing,next=Facts::Nothing;
    int32_t dash{};         // the state of the special dash, or 0
    float time{},length{};  // of its clip, in seconds
};
struct Module {
    engine::Live game;
    engine::Link link;
    engine::Notes notes;
    actor::Engine actors;
    state::Reader scenes;
    cloth::Reader cloths;
    Companions companions;
    Calls calls;
    Offsets at;
    std::string note;
    std::atomic<bool> broken{};
    Probe ticks{"CameraManager.TailLateTick"};

    // Shared under guard.
    std::mutex guard;
    Settings published;
    std::atomic<uint32_t> revision{};
    Status shown;
    std::string energies;

    // Main thread only.
    Settings active;
    uint32_t applied{};
    unsigned failing{},look{};
    std::map<std::string,Content> contents;  // by character, once seen
    std::map<std::pair<std::string,int32_t>,Kept> loops;
    std::map<std::string,Character> known;
    std::optional<std::array<int32_t,5>> hashes;
    enum Phase : uint8_t {Idle,Watching,Holding} phase{};
    Body body;
    motion::Take take;
    motion::Seam seam;
    bool fading{};
    // The game's pose and the one that was shown, newest first.
    std::array<std::vector<Transform>,3> native;
    std::array<std::vector<Transform>,2> seen;
    bool turned{}; // both made room for this frame
    std::vector<Transform> written,pose,poseBefore;
    std::vector<char> ours,moves;
    float lastStep{};
    int32_t state{},lastDash{};
    float lastTime{},clip{};
    bool explained{},performed{},expected{},on{},animated{};
    motion::Loop loop;
    float clock{},rate=1,spent{};
    double running{}; // seconds of the game's time
    std::optional<motion::Vec3> stood;
    Energy energy;
    std::array<std::pair<double,double>,2> ways{}; // seconds and metres, by held
    float lastEnergy=-1;

    std::atomic<uint64_t> holds{},laps{},refused{},writes{},failures{};
    std::array<std::atomic<uint64_t>,size_t(Release::Count)> released{},early{}; // while it went on, and before
    std::atomic<double> seconds{};
    std::atomic<bool> holding{};

    // Render thread only.
    Settings chosen;
    struct Snapshot {
        int state{};
        uint64_t holds{},released{},refused{},failures{};
        std::vector<Character> characters;
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}

template<class T> T value(Object o,size_t offset) {
    T v{};
    if (o && offset!=SIZE_MAX) std::memcpy(&v,static_cast<char *>(o)+offset,sizeof v);
    return v;
}
bool flag(Object o,size_t offset) {return value<uint8_t>(o,offset)!=0;}
bool same(const Transform &a,const Transform &b) {
    return camera::same_position(a.position,b.position) && camera::same_rotation(a.rotation,b.rotation);
}

Facts::Motion motion_of(Module &s,int32_t state) {
    if (!state) return Facts::Nothing;
    const auto &h=*s.hashes;
    return state==h[0] || state==h[1]?Facts::Special:state==h[2] || state==h[3]?Facts::Dash:state==h[4]?Facts::Sprint:Facts::Other;
}
Playing playing(Module &s,Object animator) {
    if (!s.hashes) {
        std::array<int32_t,5> h{};
        const Object fields[]={s.calls.left,s.calls.right,s.calls.plainLeft,s.calls.plainRight,s.calls.sprint};
        for (size_t i=0;i<h.size();++i) s.game.fields.field_static_get_value(fields[i],&h[i]);
        // The game has not filled them in yet.
        if (std::find(h.begin(),h.end(),0)!=h.end()) return {};
        s.hashes=h;
    }
    const auto now=s.calls.current(animator,0),next=s.calls.next(animator,0);
    Playing p{motion_of(s,now.name),motion_of(s,next.name)};
    const auto *dash=p.next==Facts::Special?&next:p.now==Facts::Special?&now:nullptr;
    if (dash) {
        p.dash=dash->name;
        p.length=dash->length;
        p.time=dash->time*dash->length;
    }
    return p;
}

void release(Module &s,Body &b) {
    for (const auto h:b.handles) if (h) s.game.api.gchandle_free(h);
    b={};
}
// What the game or a Mod hangs on a bone comes and goes.
bool visitor(std::string_view name) {return name.ends_with("(Clone)") || name.ends_with("Parent");}
bool stands(Module &s) {
    const auto &b=s.body;
    return s.game.alive(b.animator) && s.game.alive(b.root) && s.actors.animator_of(b.entity)==b.animator;
}
// The skeleton of a character, as far as the dash moves it.
void capture(Module &s,Object entity,Object animator) {
    if (s.body.animator==animator && s.body.entity==entity && stands(s) &&
        std::all_of(s.body.nodes.begin(),s.body.nodes.end(),[&](Object o) {return s.game.alive(o);})) return;
    release(s,s.body);
    Body b;
    b.entity=entity;
    b.animation=s.calls.animation(entity);
    b.animator=animator;
    b.root=s.actors.root_of(animator);
    b.object=s.calls.gameObject(animator);
    b.character=character_of(s.actors.prefab_of(s.game,b.root));
    std::vector<Object> roots,spared;
    if (s.cloths.lacks().empty()) s.cloths.moved(s.game,b.object,roots,spared);
    const auto has=[](const std::vector<Object> &list,Object o) {return std::find(list.begin(),list.end(),o)!=list.end();};
    struct Node {Object transform{};int parent=-1;bool cloth{},face{};};
    std::vector<Node> all{{b.root}};
    constexpr std::string_view wanted[]={"bip001","bip001pelvis","bip001spine","bip001spine1","bip001spine2","bip001neck","bip001head",
        "bip001lclavicle","bip001lupperarm","bip001lforearm","bip001lhand","bip001lthigh","bip001lcalf","bip001lfoot",
        "bip001rclavicle","bip001rupperarm","bip001rforearm","bip001rhand","bip001rthigh","bip001rcalf","bip001rfoot"};
    for (size_t i=0;i<all.size();++i) {
        const auto here=all[i];
        std::string name;
        if (i) {
            name=s.game.text(s.calls.name(here.transform));
            if (visitor(name)) continue;
            name=motion::plain(name);
            const bool cloth=!has(spared,here.transform) && (here.cloth || has(roots,here.transform));
            all[i].cloth=cloth;
            if (!cloth && !here.face) {
                b.nodes.push_back(here.transform);
                b.parents.push_back(here.parent);
                b.limbs.push_back(motion::body_part(name));
                const int index=int(b.nodes.size())-1;
                all[i].parent=index;
                if (std::find(std::begin(wanted),std::end(wanted),name)!=std::end(wanted)) b.joints.push_back(index);
            }
        }
        b.seats.push_back(here.transform);
        const int n=s.calls.childCount(here.transform);
        // What the head carries has its own animation, and looks at things.
        const bool face=here.face || name=="bip001head";
        for (int c=0;c<n && all.size()<maxNodes;++c)
            all.push_back({s.calls.child(here.transform,c),all[i].cloth || here.face?-1:all[i].parent,all[i].cloth,face});
    }
    auto above=s.calls.parent(b.root);
    for (int up=0;above && up<6;++up,above=s.calls.parent(above)) b.seats.push_back(above);
    for (const auto o:{b.entity,b.animation,b.animator,b.object}) if (o) b.handles.push_back(s.game.keep(o,false));
    for (const auto o:b.seats) b.handles.push_back(s.game.keep(o,false));
    s.body=std::move(b);
    const auto n=s.body.nodes.size();
    for (auto &p:s.native) p.assign(n,{});
    for (auto &p:s.seen) p.assign(n,{});
    s.written.assign(n,{});
    s.pose.assign(n,{});
    s.poseBefore.assign(n,{});
    s.ours.assign(n,0);
    s.moves.assign(n,0);
}

// The pose of the game in this frame. A bone that it did not write still
// holds what this module wrote last.
void read_pose(Module &s,bool moved) {
    s.turned=moved;
    if (moved) {
        std::rotate(s.native.begin(),s.native.end()-1,s.native.end());
        std::swap(s.seen[0],s.seen[1]);
        s.native[0]=s.native[1];
    }
    for (size_t i=0;i<s.body.nodes.size();++i) {
        if (!s.game.alive(s.body.nodes[i])) {s.ours[i]=0;continue;}
        const auto live=s.actors.local(s.body.nodes[i]);
        if (s.ours[i] && same(live,s.written[i])) continue;
        s.ours[i]=0;
        s.native[0][i]=live;
    }
}
void write_pose(Module &s,std::span<const Transform> pose) {
    for (size_t i=0;i<s.body.nodes.size();++i) {
        if (!s.moves[i] || !s.game.alive(s.body.nodes[i])) {s.seen[0][i]=s.native[0][i];continue;}
        s.actors.place(s.body.nodes[i],pose[i]);
        s.seen[0][i]=s.written[i]=pose[i];
        s.ours[i]=1;
    }
    s.writes.fetch_add(1,std::memory_order_relaxed);
}
// Bones that the animator leaves alone get back what the game had there.
void hand_back(Module &s) {
    s.fading=false;
    s.seam.clear();
    if (!stands(s)) {std::fill(s.ours.begin(),s.ours.end(),char(0));return;}
    for (size_t i=0;i<s.body.nodes.size();++i) {
        if (!s.ours[i]) continue;
        s.ours[i]=0;
        if (s.game.alive(s.body.nodes[i]) && same(s.actors.local(s.body.nodes[i]),s.written[i])) s.actors.place(s.body.nodes[i],s.native[0][i]);
    }
}

// A cut from what was shown in the last frame to another motion, of which
// the two poses before this frame are given.
void cut_from_last(Module &s,std::span<const Transform> next,std::span<const Transform> nextBefore,float nextStep,float seconds) {
    s.seam.begin(s.seen[s.turned],s.seen[!s.turned],s.lastStep,next,nextBefore,nextStep,seconds);
}

void publish(Module &s);
// Ends watching or holding. The game has long gone on, so this is about the
// picture alone.
void leave(Module &s,Release reason) {
    const bool held=s.phase==Module::Holding;
    s.phase=Module::Idle;
    s.holding=false;
    s.companions.drop(s.game,stands(s));
    s.take.clear();
    (held?s.released:s.early)[size_t(reason)].fetch_add(1,std::memory_order_relaxed);
    if (!held) return;
    publish(s);
    const float fade=fade_of(reason);
    if (!(fade>0) || !stands(s) || !(s.lastStep>0)) {hand_back(s);return;}
    cut_from_last(s,s.native[s.turned],s.native[s.turned+1],s.lastStep,fade);
    s.fading=true;
}
void refuse(Module &s,const std::string &why) {
    s.refused.fetch_add(1,std::memory_order_relaxed);
    s.notes.add("Dash "+s.body.character+" cannot go on: "+why);
    leave(s,Release::None);
}

Object performance(Module &s) {return s.calls.dashing(s.body.animation)?field(s.body.animation,s.at.request):nullptr;}
// Another performance, or an order to leave this one that is not the end of
// the dash.
bool interrupted(Module &s,Object dash) {
    if (!dash) {
        const auto other=field(s.body.animation,s.at.request);
        return other && s.calls.playing(other);
    }
    if (flag(dash,s.at.leaving)) return true;
    std::vector<Object> commands;
    s.game.append(field(dash,s.at.commands),commands);
    return std::any_of(commands.begin(),commands.end(),[&](Object c) {
        const auto reason=value<int32_t>(c,s.at.reason);
        return reason && reason!=ordinaryEnd;
    });
}
bool restarted(const Module &s,const Playing &p) {return p.dash && (p.dash!=s.lastDash || p.time<s.lastTime-.05f);}
Facts facts(Module &s,const Playing &p,Object dash,float metres,float dt) {
    Facts f;
    const auto &b=s.body;
    f.wanted=s.active.active() && s.on;
    f.yielded=dance::live() || rules::turns(b.animator);
    f.scene=s.scenes.read(s.game).away();
    f.exists=stands(s);
    if (!f.exists || !f.wanted || f.scene) return f;
    f.leads=s.actors.main()==b.entity;
    f.shown=s.calls.active(b.object);
    f.alive=s.calls.alive(b.entity);
    if (const auto ability=s.calls.ability(b.entity)) {
        f.skill=s.calls.skill(ability);
        f.stunned=s.calls.stunned(ability);
        f.hit=field(ability,s.at.attackedTimer) && s.calls.attacked(ability);
    }
    // What played on top when the dash began may run out.
    const bool any=s.calls.animating(b.animation,-1);
    s.animated&=any;
    f.action=s.calls.animating(b.animation,0) || (any && !s.animated);
    const auto movement=s.calls.movement(b.entity);
    f.mode=movement?s.calls.mode(movement):0;
    f.moving=movement && s.calls.moving(movement);
    const auto gait=movement?s.calls.gait(movement):nullptr;
    f.pressed=flag(gait,s.at.pressed) || flag(gait,s.at.stick);
    f.teleported=teleported(metres,dt);
    const auto controller=s.calls.controller();
    f.sprinting=controller && s.calls.sprinting(controller);
    f.exhausted=flag(controller,s.at.exhausted);
    f.now=p.now;
    f.next=p.next;
    f.again=restarted(s,p);
    f.ended=interrupted(s,dash) || (s.phase==Module::Watching && s.performed && !dash);
    return f;
}

// Whether the special dash of this character goes on.
Verdict judge_character(Module &s,Object animation,const std::string &character) {
    const auto extra=s.calls.extra(animation);
    const auto content=s.contents.find(character);
    return verdict(character,flag(extra,s.at.special),value<int32_t>(extra,s.at.kind)==3, // CharacterBlackboardType.SpDashLoop
                   content==s.contents.end()?nullptr:&content->second);
}
void enlist(Module &s,const std::string &character,const Verdict &v,bool present) {
    auto &c=s.known[character];
    c={character,v.support,v.reason,goes_on(s.active,character,v.support),present};
}
void publish(Module &s) {
    std::lock_guard lock(s.guard);
    s.shown.characters.clear();
    for (const auto &[_,c]:s.known) if (c.present || c.support!=Support::None) s.shown.characters.push_back(c);
    s.shown.holding=s.phase==Module::Holding?s.body.character:std::string{};
    // Both sides of the energy have to read the same.
    s.energies.clear();
    char text[96];
    for (const bool held:{true,false}) {
        const auto &side=s.energy.side(held);
        const auto &way=s.ways[held];
        std::snprintf(text,sizeof text," costs=%u/%.0f speed=%.2fm/s",side.costs,side.paid,way.first>0?way.second/way.first:0);
        s.energies+=(held?"held [":" game [")+s.energy.rates(held)+"]"+text;
    }
}
void look(Module &s) {
    std::array<Object,4> squad{};
    if (!s.actors.members(s.game,squad)) return;
    for (auto &[_,c]:s.known) c.present=false;
    for (const auto member:squad) {
        const auto animator=s.actors.animator_of(member);
        if (!s.game.alive(animator)) continue;
        const auto character=character_of(s.actors.prefab_of(s.game,s.actors.root_of(animator)));
        enlist(s,character,judge_character(s,s.calls.animation(member),character),true);
    }
    publish(s);
}

void begin(Module &s,Object entity,Object animator,const Playing &p) {
    if (s.fading && (s.body.animator!=animator || s.body.entity!=entity)) hand_back(s);
    capture(s,entity,animator);
    std::vector<Object> dashes;
    const auto extra=s.calls.extra(s.body.animation);
    s.game.append(field(field(extra,s.at.config),s.at.dashes),dashes);
    s.expected=!dashes.empty();
    // Without a performance there is nothing that could be missed.
    if (!s.expected && flag(extra,s.at.special)) s.contents.try_emplace(s.body.character,understand({},p.length));
    const auto v=judge_character(s,s.body.animation,s.body.character);
    enlist(s,s.body.character,v,true);
    // An unseen one is only watched, to learn what belongs to it.
    s.on=goes_on(s.active,s.body.character,v.support) || v.support==Support::Unseen;
    if (!s.on) return;
    if (s.body.joints.size()<8) {s.notes.add("Dash "+s.body.character+" cannot go on: no usual skeleton");return;}
    s.phase=Module::Watching;
    s.state=p.dash;
    s.clip=p.length;
    s.spent=0;
    s.explained=s.performed=false;
    s.animated=s.calls.animating(s.body.animation,-1);
    s.take.clear();
    s.take.add(s.body.nodes.size());
    s.companions.begin(s.game,s.body.seats);
}

// The first cut. From here on the picture no longer follows the game.
void hold(Module &s,Object dash,float time,float dt) {
    const auto content=s.contents.find(s.body.character);
    if (s.expected && !s.performed) return refuse(s,"its performance did not start");
    const float from=std::max(settled,s.companions.since(s.take)),now=s.take.last();
    std::optional<motion::LoopFinder> made;
    const auto finder=[&]() -> const motion::LoopFinder & {
        if (!made) made.emplace(s.take,0,s.body.parents,s.body.joints);
        return *made;
    };
    const auto key=std::pair(s.body.character,s.state);
    auto known=s.loops.find(key);
    if (known==s.loops.end() || std::abs(known->second.length-s.clip)>.01f || known->second.loop.start<from) {
        const float to=content==s.contents.end()?now:std::min(now,content->second.ending+spacing);
        const auto best=finder().best(from,to,shortestLoop);
        if (!best || best->gap>widest) return refuse(s,"no stretch of its motion repeats");
        char text[96];
        std::snprintf(text,sizeof text," repeats %.2f-%.2f s of %.2f s, %.0f cm apart",best->start,best->end,s.clip,best->gap*100);
        s.notes.add("Dash "+s.body.character+text);
        known=s.loops.insert_or_assign(key,Kept{s.clip,*best}).first;
    }
    s.loop=known->second.loop;
    // The frame that plays now is not always the end of the best stretch.
    const auto entry=std::abs(now-s.loop.end)<=2*spacing?std::optional(s.loop):finder().back(now,from,std::max(from,s.loop.end-.1f));
    if (!entry || entry->gap>widest) return refuse(s,"no stretch of its motion repeats");
    const auto entity=s.body.entity;
    if (const auto no=s.companions.take(s.game,dash,s.take,s.calls.ability(entity),s.calls.model(entity))) {
        if (no->lasting) {
            s.contents[s.body.character].blocker=no->why;
            enlist(s,s.body.character,judge_character(s,s.body.animation,s.body.character),true);
            publish(s);
        }
        return refuse(s,no->why);
    }
    // What the dash does not move stays with the game, except for the body.
    const auto first=s.take.at(0,0);
    for (size_t i=0;i<s.moves.size();++i) {
        bool moved=s.body.limbs[i]!=0;
        for (size_t f=1;f<s.take.size() && !moved;++f) moved=!same(first[i],s.take.at(0,f)[i]);
        s.moves[i]=moved;
    }
    s.rate=s.spent>.1f?std::clamp((now-s.take.first())/s.spent,.25f,4.f):1;
    const float ahead=dt*s.rate;
    s.clock=entry->start+std::clamp(time-now,0.f,ahead);
    s.take.sample(0,s.clock-ahead,s.pose);
    s.take.sample(0,s.clock-2*ahead,s.poseBefore);
    cut_from_last(s,s.pose,s.poseBefore,dt,seamSeconds);
    s.fading=false;
    s.phase=Module::Holding;
    s.holding=true;
    s.holds.fetch_add(1,std::memory_order_relaxed);
    publish(s);
}
void go_on(Module &s,float dt) {
    const float ahead=dt*s.rate;
    s.clock+=ahead;
    if (const float end=std::min(s.loop.end,s.take.last());s.clock>=end) {
        s.clock=s.loop.start+std::min(s.clock-end,end-s.loop.start);
        s.take.sample(0,s.clock-ahead,s.pose);
        s.take.sample(0,s.clock-2*ahead,s.poseBefore);
        if (dt>0) cut_from_last(s,s.pose,s.poseBefore,dt,seamSeconds);
        s.laps.fetch_add(1,std::memory_order_relaxed);
    }
    s.seconds.store(s.seconds.load(std::memory_order_relaxed)+dt,std::memory_order_relaxed);
}
void show(Module &s,Object dash,float dt) {
    s.take.sample(0,s.clock,s.pose);
    s.seam.step(dt);
    s.seam.apply(s.pose);
    write_pose(s,s.pose);
    s.companions.step(s.game,dash,s.take,s.clock,s.running);
}

bool passing(Release reason) {
    using enum Release;
    return reason==Hit || reason==Skill || reason==Action || reason==Turn || reason==Climb || reason==Stopped || reason==Unknown;
}
void watch(Module &s,const Playing &p,Object dash,bool tired,float dt) {
    if (dash) s.performed=true;
    if (dash && !s.explained) {
        s.explained=true;
        const auto content=s.companions.read(s.game,dash,s.clip);
        s.contents[s.body.character]=content;
        const auto v=judge_character(s,s.body.animation,s.body.character);
        enlist(s,s.body.character,v,true);
        char text[64];
        std::snprintf(text,sizeof text," until %.2f s of %.2f s",content.ending,s.clip);
        s.notes.add("Dash "+s.body.character+" support="+std::string(support_name(v.support))+text+(v.reason.empty()?"":": "+v.reason));
        publish(s);
        if (!goes_on(s.active,s.body.character,v.support)) return leave(s,Release::Off);
    }
    if (s.take.size()) s.spent+=dt;
    const auto content=s.contents.find(s.body.character);
    const auto known=s.loops.find({s.body.character,s.state});
    const float end=known!=s.loops.end() && std::abs(known->second.length-s.clip)<=.01f?known->second.loop.end:
                    content!=s.contents.end()?content->second.ending:s.clip*.6f;
    const bool cut=p.time>=end && s.take.size()>2 && s.lastStep>0 && dt>0;
    // The dash may take the last energy. What counts is whether some is there
    // when the picture would go on alone.
    if (cut && tired) return leave(s,Release::Exhausted);
    const bool opened=!s.take.size() || p.time-s.take.last()>=spacing || (cut && p.time>s.take.last());
    if (opened) {
        s.take.frame(p.time);
        s.take.put(0,s.native[0]);
    }
    if (dash) s.companions.watch(s.game,dash,s.take,opened);
    if (cut) hold(s,dash,p.time,dt);
}

// `held`: the picture went on alone until now. A dash out of it costs what
// every dash does.
void measure(Module &s,bool held,float metres,float dt) {
    const auto controller=s.calls.controller();
    if (!controller) {s.lastEnergy=-1;return;}
    const float now=value<float>(controller,s.at.energy);
    if (s.lastEnergy>=0 && dt>0 && s.calls.sprinting(controller)) {
        if (!flag(controller,s.at.exhausted))
            s.energy.sample(held,value<float>(controller,s.at.since),s.lastEnergy,now,s.calls.most(controller),dt);
        if (!teleported(metres,dt)) {
            s.ways[held].first+=dt;
            s.ways[held].second+=metres;
        }
    }
    s.lastEnergy=now;
}
// How far the character came since the last frame, along the ground.
float travelled(Module &s,Object root) {
    const auto at=s.actors.pose(root).position;
    const auto way=s.stood?at-*s.stood:motion::Vec3{};
    s.stood=at;
    return std::sqrt(way.x*way.x+way.z*way.z);
}

void work(Module &s,float dt) {
    s.running+=dt;
    s.companions.idle();
    if (s.active.active() && ++s.look>=lookInterval) {
        s.look=0;
        look(s);
    }
    const auto entity=s.actors.main();
    const auto animator=entity?s.actors.animator_of(entity):nullptr;
    const bool there=s.game.alive(animator);
    // A frame in which the game stands still shows the last picture again.
    const bool moved=dt>0;
    const float metres=there?travelled(s,s.actors.root_of(animator)):0;
    const bool lively=s.phase!=Module::Idle || s.fading,held=s.phase==Module::Holding;
    if (lively && stands(s)) read_pose(s,moved);
    Playing p;
    if (there) p=playing(s,animator);

    if (s.phase!=Module::Idle) {
        const auto dash=stands(s)?performance(s):nullptr;
        auto f=facts(s,p,dash,metres,dt);
        const bool watching=s.phase==Module::Watching,tired=f.exhausted;
        f.exhausted&=!watching;
        auto reason=judge(f);
        if (watching) {
            // What was before the dash may take a moment to end. All of it
            // counts again when the picture goes on alone.
            if (p.time<settled && passing(reason)) reason=Release::None;
            if (reason!=Release::None || !p.dash) leave(s,reason);
            else watch(s,p,dash,tired,dt);
        } else {
            if (reason==Release::None) go_on(s,dt);
            else leave(s,reason);
        }
        if (s.phase==Module::Holding) show(s,dash,dt);
    }
    if (s.active.active()) measure(s,held,metres,dt);
    // Another dash of its own follows the one before at once.
    const bool fresh=restarted(s,p) && p.time<freshness;
    s.lastDash=p.dash;
    s.lastTime=p.time;
    if (fresh && there && s.phase==Module::Idle && s.active.active() && !dance::live()) {
        const auto before=s.body.animator;
        begin(s,entity,animator,p);
        if (s.phase==Module::Watching && (!lively || before!=animator)) read_pose(s,true);
    }
    if (s.phase==Module::Holding) {
        if (moved) s.lastStep=dt;
        return;
    }
    if (s.fading) {
        s.pose=s.native[0];
        s.seam.step(dt);
        if (!stands(s) || !s.seam.active()) hand_back(s);
        else {
            s.seam.apply(s.pose);
            write_pose(s,s.pose);
        }
    }
    if (!s.fading && s.phase==Module::Watching) s.seen[0]=s.native[0];
    if (moved) s.lastStep=dt;
}
// A managed exception must not unwind into the game's caller.
template<class F> void guarded(Module &s,F work) {
    try {
        work();
        s.failing=0;
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        try {
            if (s.phase==Module::Holding) s.released[size_t(Release::Failed)].fetch_add(1,std::memory_order_relaxed);
            s.phase=Module::Idle;
            s.holding=false;
            s.companions.drop(s.game);
            hand_back(s);
        } catch (...) {}
        s.fading=false;
        if (++s.failing<failureLimit) return;
        s.broken=true;
        s.notes.add("Dash stopped after repeated failures");
    }
}
void tick(void *manager,float dt) {
    auto &s=mod();
    s.ticks.hit();
    if (!manager || !s.link.on_main() || s.broken.load(std::memory_order_relaxed)) return;
    const auto revision=s.revision.load(std::memory_order_acquire);
    // Switched off and nothing left to hand back: one comparison.
    if (revision==s.applied && !s.active.active() && s.phase==Module::Idle && !s.fading && !s.body.animator && s.companions.empty()) return;
    guarded(s,[&] {
        if (revision!=s.applied) {
            {
                std::lock_guard lock(s.guard);
                s.active=s.published;
            }
            s.applied=revision;
            s.look=lookInterval;
            // What could not go on gets another chance.
            s.contents.clear();
            s.explained=false;
            for (auto &[name,c]:s.known) c.on=goes_on(s.active,name,c.support);
            // Who is no longer wanted is let go of by the next judgement.
            if (s.phase!=Module::Idle) s.on=goes_on(s.active,s.body.character,s.known[s.body.character].support);
        }
        work(s,dt);
        if (!s.active.active() && s.phase==Module::Idle && !s.fading) {
            if (s.body.animator) publish(s);
            release(s,s.body);
            s.stood.reset();
            s.lastEnergy=-1;
        }
    });
}

bool discover(Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    s.actors.bind(b);
    s.scenes.bind(b);
    s.cloths.bind(b);
    s.companions.bind(b);
    auto &c=s.calls;
    auto &at=s.at;
    const auto entity=b.type("Beyond.Gameplay.Core","Entity"),animation=b.type("Beyond.Gameplay.View","CharacterAnimationComponent");
    const auto movement=b.type("Beyond.Gameplay.Core","MovementComponent"),gait=b.type("Beyond.Gameplay.Core","MoveGait");
    const auto ability=b.type("Beyond.Gameplay.Core","AbilitySystem"),controller=b.type("Beyond.Gameplay.Core","PlayerController");
    const auto animator=b.type("UnityEngine","Animator"),transform=b.type("UnityEngine","Transform");
    const auto component=b.type("UnityEngine","Component"),objects=b.type("UnityEngine","GameObject");
    const auto handle=b.type("Beyond.Gameplay.Core.CharInteractPerform","CharPerformHandleBase");
    const auto extra=b.type("Beyond.Gameplay.View.Animation","CharacterAnimExtraData");
    b.call(c.animation,entity,"get_animatorCom",Class,{});
    b.call(c.movement,entity,"get_movementComponent",Class,{});
    b.call(c.ability,entity,"get_abilityCom",Class,{});
    b.call(c.model,entity,"get_modelCom",Class,{});
    b.call(c.alive,entity,"get_alive",Boolean,{});
    b.call(c.gait,movement,"get_moveGait",Class,{});
    b.call(c.moving,movement,"get_isMoving",Boolean,{});
    b.call(c.mode,movement,"get_moveMode",ValueType,{});
    b.call(c.skill,ability,"get_inSkill",Boolean,{});
    b.call(c.stunned,ability,"get_isStunned",Boolean,{});
    b.call(c.attacked,ability,"get_isMainCharacterAttacked",Boolean,{});
    b.call(c.extra,animation,"get_extraData",Class,{});
    b.call(c.dashing,animation,"IsPlayingSpDashPerform",Boolean,{});
    b.call(c.animating,animation,"IsPlayingAnyMontage",Boolean,{{Int32}});
    b.call(c.playing,handle,"get_isPlaying",Boolean,{});
    b.call(c.current,animator,"GetCurrentAnimatorStateInfo",ValueType,{{Int32}});
    b.call(c.next,animator,"GetNextAnimatorStateInfo",ValueType,{{Int32}});
    b.call(c.controller,b.type("Beyond.Gameplay","GameInstance"),"get_playerController",Class,{},true);
    b.call(c.sprinting,controller,"get_isMainCharacterSprinting",Boolean,{});
    b.call(c.most,controller,"get_maxDashCount",Float,{});
    b.call(c.gameObject,component,"get_gameObject",Class,{});
    b.call(c.parent,transform,"get_parent",Class,{});
    b.call(c.childCount,transform,"get_childCount",Int32,{});
    b.call(c.child,transform,"GetChild",Class,{integer});
    b.call(c.name,b.type("UnityEngine","Object"),"get_name",String,{});
    b.call(c.active,objects,"get_activeInHierarchy",Boolean,{});
    c.left=b.statics(animation,"HASH_SP_DASH_L");
    c.right=b.statics(animation,"HASH_SP_DASH_R");
    c.plainLeft=b.statics(animation,"HASH_DASH_L");
    c.plainRight=b.statics(animation,"HASH_DASH_R");
    c.sprint=b.statics(b.type("Beyond.Gameplay.View","CharacterAnimationBlackboard"),"HASH_STATE_SPRINT");
    at.request=b.offset(animation,"m_currentRequest"); // its first field is the performance
    at.pressed=b.offset(gait,"m_sprintPressed");
    at.stick=b.offset(gait,"m_joyStickSprintPressed");
    at.attackedTimer=b.offset(ability,"m_mainCharacterAttackedTimer");
    at.energy=b.offset(controller,"<currentDashCount>k__BackingField");
    at.exhausted=b.offset(controller,"<isInDashOverdraft>k__BackingField");
    at.since=b.offset(controller,"m_timeFromLastDash");
    at.special=b.offset(extra,"hasSpDash");
    at.kind=b.offset(extra,"characterBlackboardType");
    at.config=b.offset(extra,"spDashConfig");
    at.dashes=b.offset(b.type("Beyond.Gameplay.View.Animation","CharacterSpecialDashConfig"),"spDashes");
    at.commands=b.offset(handle,"m_interruptCommands");
    at.leaving=b.offset(handle,"m_pendingForceExit");
    at.reason=b.offset(b.type("Beyond.Gameplay.Core.CharInteractPerform","InterruptCommandData"),"reason");
    Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    // Effects and props have to go on with the motion, or it does not.
    if (!s.companions.lacks().empty()) b.lack(s.companions.lacks());
    if (!b.missing->empty()) return false;
    if (!world::attach(entry(late.info,b.game),world::Dash,&tick)) {
        b.lack("TailLateTick hook");
        return false;
    }
    s.ticks.hooked.store(true,std::memory_order_release);
    return true;
}
}

void configure(const std::filesystem::path &base,std::ostream &log) {
    auto &s=mod();
    auto next=read_settings(base,s.chosen);
    if (!next.valid) {
        log<<"Dash settings unrecognised, keeping previous selection\n";
        next.valid=true;
    }
    if (next==s.chosen && !s.broken) return;
    s.chosen=next;
    s.broken=false;
    s.notes.clear();
    {
        std::lock_guard lock(s.guard);
        s.published=next;
        s.shown.enabled=next.active();
    }
    s.revision.fetch_add(1,std::memory_order_release);
    log<<"Dash "<<(next.active()?"on":"off")<<" named="<<next.characters.size()<<'\n';
    s.link.request(next.active());
}
void on_frame() {
    auto &s=mod();
    s.link.on_frame(s.game.api,s.game.fields,&discover);
}
Status status() {
    auto &s=mod();
    Status out;
    {
        std::lock_guard lock(s.guard);
        out=s.shown;
    }
    out.state=engine::label(s.link.state.load());
    out.holds=s.holds.load();
    out.laps=s.laps.load();
    out.refused=s.refused.load();
    out.seconds=s.seconds.load();
    if (!s.holding.load()) out.holding.clear();
    for (size_t i=1;i<size_t(Release::Count);++i) if (const auto n=s.released[i].load()) out.released.emplace_back(release_name(Release(i)),n);
    if (s.link.state.load()==engine::Link::Unavailable) out.missing=s.link.missing;
    return out;
}
void report(std::ostream &log) {
    auto &s=mod();
    s.notes.write(log);
    const auto now=status();
    uint64_t released=0;
    for (const auto &[_,n]:now.released) released+=n;
    Module::Snapshot snapshot{s.link.state.load(),now.holds,released,now.refused,s.failures.load(),now.characters};
    if (snapshot==s.reported || (snapshot.state==engine::Link::Idle && s.reported.state==engine::Link::Idle)) return;
    s.reported=std::move(snapshot);
    log<<"Dash "<<now.state<<" holds="<<now.holds<<" seconds="<<std::lround(now.seconds)<<" laps="<<now.laps<<" refused="<<now.refused
       <<" writes="<<s.writes.load()<<" failures="<<s.failures.load()<<" released=\"";
    for (size_t i=0;i<now.released.size();++i) log<<(i?", ":"")<<now.released[i].first<<' '<<now.released[i].second;
    // Dashes that ended before the picture would have gone on alone.
    log<<"\" early=\"";
    for (size_t i=1,n=0;i<size_t(Release::Count);++i) if (const auto count=s.early[i].load()) log<<(n++?", ":"")<<release_name(Release(i))<<' '<<count;
    log<<"\" characters=\"";
    for (size_t i=0;i<now.characters.size();++i) {
        const auto &c=now.characters[i];
        log<<(i?", ":"")<<c.name<<' '<<support_name(c.support)<<(c.on?" on":" off");
    }
    log<<'"';
    if (!now.missing.empty()) log<<" missing="<<now.missing;
    if (s.link.settled() && !s.note.empty()) log<<" ("<<s.note<<')';
    log<<'\n';
    std::string energies;
    {
        std::lock_guard lock(s.guard);
        energies=s.energies;
    }
    // Per second, by the seconds after a dash.
    if (now.holds && !energies.empty()) log<<"Dash energy "<<energies<<'\n';
    log.flush();
}
}
