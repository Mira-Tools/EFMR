#include "dance.h"
#include "actor_rig.h"
#include "bone_rules.h"
#include "camera.h"
#include "camera_settings.h"
#include "cloth.h"
#include "dance_settings.h"
#include "face.h"
#include "game_state.h"
#include "ground.h"
#include "live_scene.h"
#include "sounds.h"
#include "stand_ins.h"
#include "world_tick.h"
#include "motion/cast.h"
#include "motion/clock.h"
#include "motion/music.h"
#include "motion/performance.h"
#include "motion/puppet.h"
#include "motion/stage.h"
#include "script/replace_file.h"
#include "script/scripts.h"
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <optional>
#include <ostream>
#include <thread>
#include <unordered_set>

namespace ef::dance {
namespace {
using namespace il2cpp;
using engine::Binder;
using engine::Call;
using motion::Transform;
using camera::Vec3;
// Metres per MMD unit, and the height of the head bone of the model most
// motions are made on. Camera work is measured against it.
constexpr float unit=.08f,headUnits=15.255f;
// Ignore walking right after the start: the key press may end a run.
constexpr float settleSeconds=.5f;
// The longest the clock waits for a soundtrack that is being opened.
constexpr double musicPatience=3;
constexpr const char *muteName="EFMR.Motion";
// Metres and degrees per second of a held key.
constexpr float placeSpeed=1,placeLift=.3f,placeTurn=90;
// A character that is drawn further from where the game has it loses its
// light, its shadow and in the end its picture.
constexpr float farthest=5;
// Places are saved once they rest this long.
constexpr uint64_t saveDelay=1000;

struct Bone {
    Transform game;
    bool valid{};
};
// A bone that the motion leaves to the game and that a hand on its anchor or
// the mouse turns all the same.
struct Loose {int bone{};Object object{};Transform game,written;};
struct Dancer {
    actor::Rig rig;
    face::Rig face;
    // One of the two. Neither for the place of a camera without a dancer.
    std::unique_ptr<motion::Retarget> map;
    std::unique_ptr<motion::BakedPose> baked;
    std::unique_ptr<motion::Skirt> skirt; // null when cloth or nothing hangs there
    size_t part{};
    int number{};    // from 1, as contacts count them
    std::string name;     // the prefab
    int standIn=-1;       // among the stand-ins, or a character of the squad
    Vec3 aside{};         // of a stand-in's root, from its place
    motion::Place base;   // where it would dance if nobody moved it
    motion::Place place;
    bool settled{};       // the place has been chosen once
    Vec3 probed{};        // where the ground was last looked for
    std::optional<float> floor;
    Transform root;  // in this frame
    bool ruled{};    // bones gave way to others
    std::vector<motion::Placement> placed;
    // Parallel to placed: the game's own pose, the transform, and its pose.
    std::vector<Bone> bones;
    std::vector<Object> objects;
    std::vector<Transform> written;
    std::vector<int> slots; // by bone of the rig, its place in the lists, or -1
    // The whole skeleton after the rules, for what depends on it. Bones on the
    // way to an anchor that the motion does not move are read from the game.
    motion::Figure figure;
    motion::Arms arms;
    motion::Twists twists;
    std::vector<int> watched;
    std::vector<Transform> asked; // the game's poses of the watched bones in this frame
    std::vector<Loose> loose;
    bool carried{};               // the figure of this frame has been written down
    std::unique_ptr<motion::Puppet> puppet; // once the mouse took hold of it
    bool dances() const {return map || baked;}
    std::span<const camera::Vec3> positions() const {return map?map->positions():baked->positions();}
    std::span<const camera::Quat> rotations() const {return map?map->rotations():baked->rotations();}
};
// The part of a dancer that the mouse holds, and where it took it.
struct Grab {int number{};motion::Puppet::Part part{};Vec3 at{};};
// A contact of the performance and the bone it leads to.
struct Grip {const motion::Contact *contact{};int bone=-1;};
// A performance that waits for its stand-ins.
struct Waiting {std::shared_ptr<const motion::Performance> show;};
struct Order {
    std::shared_ptr<const motion::Performance> start;
    bool stop{};
    std::optional<bool> pause,loop;
    std::optional<double> seek;
};

struct Module {
    engine::Live game;
    engine::Link link;
    actor::Engine actors;
    face::Engine faces;
    cloth::Reader cloths;
    ground::Reader grounds;
    stand_ins::Troupe troupe;
    void *frameEntry{}; // for frames the game does not tick
    state::Reader scenes;
    Call<int32_t()> frameCount;
    Call<bool(Object)> idling;
    Call<void(Object,bool)> stopIdling;
    Call<Object(Object)> musicSystem;
    Call<void(Object,Object)> mute,unmute;
    Object audioManager{};
    // The cursor in the world, for a hand that is dragged.
    Call<Object()> camera;
    Call<motion::Ray(Object,Vec3)> cursorRay;
    Call<Vec3()> cursor;
    std::string cursorLacks;
    // What the module lacks without being unavailable. Written by the
    // connecting thread before it publishes the state.
    std::string note;
    // The originals behind the hooks, stored before each is enabled.
    void (*updateSolver)(Object,const void *){};
    void (*clothUpdate)(Object,const void *){};
    void (*playIdle)(Object,Object,const void *){};
    void (*updateFace)(Object,float,const void *){};
    // Someone dances: the hooks have work.
    std::atomic<bool> live{};
    Probe tick{"CameraManager.TailLateTick"},solver{"BipedIK.UpdateSolver"},cloth{"ClothManager.ClothUpdate"};

    // Shared under guard.
    std::mutex guard;
    Settings published;
    std::vector<motion::Set> sets;
    std::vector<std::string> problems,notes;
    uint32_t generation{};
    bool scanned{};
    Order order;
    Status status;
    std::atomic<uint32_t> ticket{},revision{},scripts{};
    // A performance was asked for, by a tool or by a key.
    std::atomic<bool> asked{};
    // Where the dancers are put. Keys and tools change it, the file keeps it.
    Places places{};
    std::atomic<uint32_t> placeRevision{};
    uint64_t placesChanged{}; // when, or 0 while the file has them
    std::vector<Placed> cast;

    // Main thread only.
    Settings active;
    uint32_t applied{},loaded{};
    std::shared_ptr<const motion::Performance> show;
    Waiting waiting;
    std::vector<Dancer> dancers;
    std::vector<Grip> grips;
    Grab grab;
    Places spots{};
    uint32_t arranged{};
    int selected{};       // whom the keys move
    int64_t lastKeys{};
    motion::Place origin,center; // the stage as the game had it, and where it is
    std::vector<motion::Pose> poses;
    motion::Clock clock;
    motion::Music music;
    bool musicAsked{};
    double musicWait{};
    float loud{}; // the volume the music has
    float weight{},fade{},headScale=1;
    double running{};
    bool ending{},paused{},held{};
    int32_t frame=-1;
    int64_t last{};
    unsigned keys{};
    Weak muted{};
    int muteCheck{};

    std::atomic<uint64_t> starts{},stops{},writes{},failures{},skippedSolvers{},clothWrites{},faceWrites{},contacts{};
    // Of the stand-ins: loads, copies, destroyed copies and released files.
    std::array<std::atomic<uint64_t>,4> brought{};
    std::atomic<float> outOfReach{}; // metres between a hand and its anchor, in the last frame with contacts
    std::atomic<const char *> lastStop{""};

    // Render thread only.
    std::filesystem::path base;
    Settings chosen;
    std::atomic<uint32_t> scans{};
    uint64_t frames{};
    struct Snapshot {
        int state{};
        uint64_t starts{},stops{},failures{};
        uint32_t generation{};
        uint64_t released{};
        std::string problem;
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
bool on_main(const Module &s) {return s.link.on_main();}
// Where a performance stands in the list, which can change while it plays.
// Both with the guard held.
int32_t listed(const Module &s,const std::string &id) {
    const auto it=std::find_if(s.sets.begin(),s.sets.end(),[&](const motion::Set &set) {return set.id==id;});
    return it==s.sets.end()?-1:int32_t(it-s.sets.begin());
}
void replace(Module &s,std::vector<motion::Set> next) {
    const auto id=s.status.current>=0 && size_t(s.status.current)<s.sets.size()?s.sets[size_t(s.status.current)].id:std::string{};
    // Tools may go on with a list whose indices mean the same.
    const bool same=std::equal(next.begin(),next.end(),s.sets.begin(),s.sets.end(),[](const auto &a,const auto &b) {return a.id==b.id;});
    s.sets=std::move(next);
    if (!s.scanned || !same) ++s.generation;
    s.status.current=listed(s,id);
}
float smooth(float t) {return t*t*(3-2*t);}
camera::Quat inverse(camera::Quat q) {return {-q.x,-q.y,-q.z,q.w};}
// How much of the performance shows, eased.
float presence(const Module &s) {return smooth(std::clamp(s.weight,0.f,1.f));}
bool hook_faces(Module &s);
bool same(const Transform &a,const Transform &b) {
    return camera::same_position(a.position,b.position) && camera::same_rotation(a.rotation,b.rotation);
}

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

void note(Module &s,std::string text) {
    std::lock_guard lock(s.guard);
    s.notes.push_back(std::move(text));
}

// The game's own music pauses its place in the world under this name and
// resumes when the name is taken back from the same object.
void quiet_game(Module &s,bool quiet) {
    if (!s.mute || !s.unmute || !s.musicSystem) return;
    const auto held=s.muted?s.game.api.gchandle_get_target(s.muted):nullptr;
    const auto manager=quiet?s.game.read_static(s.audioManager):nullptr;
    const auto system=manager?s.musicSystem(manager):nullptr;
    if (held==system && (held || !s.muted)) return;
    const auto name=s.game.api.string_new(muteName);
    if (held) s.unmute(held,name);
    if (s.muted) s.game.api.gchandle_free(s.muted);
    s.muted=0;
    if (!system) return;
    s.mute(system,name);
    s.muted=s.game.keep(system,false);
}

// Hands every bone back where nothing else wrote since. The animator takes
// over with the next frame.
void leave(Module &s,Dancer &d) {
    // A stand-in is taken away as it is.
    if (d.standIn<0) try {
        if (s.actors.exists(s.game,d.rig)) {
            for (size_t i=0;i<d.bones.size();++i) {
                const auto t=d.objects[i];
                if (!d.bones[i].valid || !s.game.alive(t)) continue;
                const auto now=s.actors.local(t);
                if (same(now,d.written[i])) s.actors.place(t,d.bones[i].game);
            }
            for (const auto &l:d.loose) if (s.game.alive(l.object) && same(s.actors.local(l.object),l.written)) s.actors.place(l.object,l.game);
            s.actors.grow(s.game,d.rig,false);
            if (!d.face.empty()) s.faces.restore(s.game,d.face);
        }
    } catch (...) {
        // One dancer that cannot be restored must not keep the others.
        s.failures.fetch_add(1,std::memory_order_relaxed);
    }
    rules::take_back(d.rig.animator);
    s.faces.release(s.game,d.face);
    s.actors.release(s.game,d.rig);
}
void dismiss(Module &s) {
    s.waiting={};
    if (!s.troupe.empty()) s.troupe.dismiss(s.game);
}
void finish(Module &s,const char *why) {
    {
        std::lock_guard lock(s.guard);
        s.cast.clear();
    }
    // Without a performance there may still be dancers of one that failed to
    // begin.
    if (!s.show && s.dancers.empty()) return;
    s.live=false;
    s.lastStop=why;
    s.stops.fetch_add(1,std::memory_order_relaxed);
    s.show.reset();
    s.music.stop();
    camera::stage(nullptr);
    s.clock={};
    for (auto &d:s.dancers) leave(s,d);
    s.dancers.clear();
    s.grips.clear();
    s.grab={};
    dismiss(s);
    try {quiet_game(s,false);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
    publish(s,Status::Idle);
}
void end(Module &s,const char *why,float fade) {
    if (s.ending || !s.show) return;
    s.ending=true;
    s.fade=fade;
    s.lastStop=why;
}

// A dance goes on without its face, whatever keeps it from moving.
void drop_face(Module &s,Dancer &d) {
    s.failures.fetch_add(1,std::memory_order_relaxed);
    s.faces.release(s.game,d.face);
}
void take_face(Module &s,Dancer &d,const motion::Vmd &expression,const motion::Vmd &body) {
    if (!s.active.face || !motion::expressive(expression)) return;
    std::string text="face unavailable: missing "+s.faces.lacks();
    try {
        if (s.faces.lacks().empty() && s.faces.capture(s.game,d.rig.entity,expression,body,d.face,text) &&
            !hook_faces(s)) {
            text="face unavailable: hook";
            s.faces.release(s.game,d.face);
        }
    } catch (...) {
        text="face unavailable: failed";
        drop_face(s,d);
    }
    note(s,std::move(text));
}

// The skirt of a character, except for what the game's cloth moves.
void take_skirt(Module &s,Dancer &d) {
    auto strands=motion::Skirt::find(d.rig.bind,s.active.skirtBones);
    if (strands.empty()) return;
    const auto first=d.rig.bind[size_t(strands[0][0])].name;
    if (const auto &lacks=s.cloths.lacks();!lacks.empty()) return note(s,"skirt unavailable: missing "+lacks);
    std::vector<Object> roots,spared;
    s.cloths.moved(s.game,s.actors.model(d.rig),roots,spared);
    const auto has=[](const std::vector<Object> &list,Object o) {return std::find(list.begin(),list.end(),o)!=list.end();};
    const auto taken=[&](int bone) {
        for (;bone>0;bone=d.rig.bind[size_t(bone)].parent) {
            if (has(spared,d.rig.bones[size_t(bone)])) return false;
            if (has(roots,d.rig.bones[size_t(bone)])) return true;
        }
        return false;
    };
    // A converted performance may bring the poses of the skirt itself.
    if (d.baked) std::erase_if(strands,[&](const auto &strand) {
        return std::any_of(strand.begin(),strand.end(),[&](int b) {return d.baked->drives_bone(b);});
    });
    const auto all=strands.size();
    std::erase_if(strands,[&](const auto &strand) {return std::any_of(strand.begin(),strand.end(),taken);});
    if (!strands.empty()) d.skirt=std::make_unique<motion::Skirt>(d.rig.bind,strands);
    note(s,"skirt strands="+std::to_string(strands.size())+" cloth="+std::to_string(all-strands.size())+" first="+first);
}

Dancer *by_number(Module &s,int number) {
    const auto it=std::find_if(s.dancers.begin(),s.dancers.end(),[&](const Dancer &d) {return d.number==number && d.dances();});
    return it==s.dancers.end()?nullptr:&*it;
}
// Finds the bones that hands reach for. The dancers are all there.
void take_contacts(Module &s) {
    const auto &all=s.show->set.contacts;
    for (const auto &c:all) {
        const auto *hand=by_number(s,c.dancer),*goal=c.other?by_number(s,c.other):hand;
        std::string why;
        Grip grip{&c};
        if (!hand || !goal) why="dancer missing";
        else if (!hand->arms.has(c.left)) why="no such hand";
        else if (!c.stage) {
            const auto wanted=motion::plain(c.bone);
            for (size_t i=0;i<goal->rig.bind.size() && grip.bone<0;++i) if (motion::plain(goal->rig.bind[i].name)==wanted) grip.bone=int(i);
            if (grip.bone<0) why="no bone "+c.bone;
        }
        if (why.empty()) s.grips.push_back(grip);
        else note(s,c.name+" left out: "+why);
    }
    if (!all.empty()) note(s,"contacts="+std::to_string(s.grips.size())+" of "+std::to_string(all.size()));
}

// Who of the squad dances what, and who has to be brought in.
struct Cast {Object leader{};std::vector<Object> others;std::vector<motion::Role> roles;std::vector<std::string> left;};
bool choose(Module &s,const motion::Performance &show,Cast &out) {
    std::array<Object,4> squad{};
    out.leader=s.actors.main();
    if (!out.leader || !s.actors.members(s.game,squad)) {problem(s,"no character in the world");return false;}
    std::vector<std::string> names;
    for (const auto member:squad) if (member && member!=out.leader) {
        const auto animator=s.actors.animator_of(member);
        if (!s.game.alive(animator)) continue;
        out.others.push_back(member);
        names.push_back(s.actors.prefab_of(s.game,s.actors.root_of(animator)));
    }
    const auto parts=show.dancers.size();
    out.roles=motion::choose_cast(parts,show.set.casts()?show.set.characters:s.active.cast,names,parts==1 && s.active.squad,
                                  s.active.standIns,out.left);
    return true;
}
// Root space, where a motion has its dancer at the start, from the middle.
Vec3 opening(const motion::Performance &show,Dancer &d) {
    if (d.baked) d.baked->apply(0,d.placed);
    else {
        motion::Pose pose;
        show.dancers[d.part].solver->evaluate(0,pose);
        d.map->apply(pose,d.placed);
    }
    d.placed.clear();
    for (size_t i=0;i<d.rig.bind.size();++i) if (motion::plain(d.rig.bind[i].name)=="bip001pelvis") {
        const auto way=(d.positions()[i]-d.rig.bind[i].position)*d.rig.size;
        return {way.x,0,way.z};
    }
    return {};
}

bool begin(Module &s,std::shared_ptr<const motion::Performance> show) {
    std::string why;
    Cast cast;
    if (!choose(s,*show,cast)) {dismiss(s);return false;}
    for (const auto &name:cast.left) note(s,name+" left out: not in the squad");
    std::vector<char> used(s.troupe.actors().size());
    auto &center=s.origin={};
    float head=0;
    size_t row=0;
    for (const auto &role:cast.roles) {
        Dancer d;
        const bool lead=role.number==1;
        Object animator{};
        if (role.standIn.empty()) animator=s.actors.animator_of(lead?cast.leader:cast.others[size_t(role.member)]);
        else {
            const auto actors=s.troupe.actors();
            for (size_t k=0;k<actors.size() && d.standIn<0;++k) if (!used[k] && actors[k].prefab==role.standIn) d.standIn=int(k);
            if (d.standIn<0) continue;
            const auto &actor=actors[size_t(d.standIn)];
            used[size_t(d.standIn)]=1;
            if (actor.phase!=stand_ins::Troupe::Standing) {note(s,role.standIn+" left out: "+actor.why);continue;}
            s.troupe.show(s.game,size_t(d.standIn));
            animator=s.actors.animator_in(actor.object);
        }
        // The bones of its rules are the game's again when they are read.
        rules::lend(animator);
        d.number=role.number;
        d.part=role.part;
        const auto *part=show->dancers.empty()?nullptr:&show->dancers[d.part];
        const motion::BakedBody *body{};
        std::unordered_set<std::string> named;
        if (part && part->baked) for (const auto &b:part->baked->bodies) for (const auto &t:b.bones) named.insert(motion::plain(t.name));
        for (const auto &c:show->set.contacts) if (!c.stage && (c.other?c.other:c.dancer)==d.number) named.insert(motion::plain(c.bone));
        const bool taken=d.standIn<0?s.actors.capture(s.game,lead?cast.leader:cast.others[size_t(role.member)],d.rig,why,s.active.skirt,&named):
                                     s.actors.capture_model(s.game,animator,d.rig,why,s.active.skirt,&named);
        if (!taken) {
            rules::take_back(animator);
            if (lead) {problem(s,why);dismiss(s);return false;}
            note(s,"dancer "+std::to_string(d.number)+" left out: "+why);
            continue;
        }
        try {
            if (part && part->baked) {
                // Each takes the build for its own legs, stand-ins too.
                const float leg=motion::leg_length(d.rig.bind)*d.rig.size;
                body=&part->baked->fit(leg);
                d.baked=std::make_unique<motion::BakedPose>(*part->baked,*body,d.rig.bind);
                char line[160];
                std::snprintf(line,sizeof line,"converted body=%zu/%zu leg=%.3f madeFor=%.3f bones=%zu unused=%zu",
                    size_t(body-part->baked->bodies.data())+1,part->baked->bodies.size(),leg,body->leg,d.baked->size(),d.baked->unused.size());
                note(s,line);
            } else d.map=std::make_unique<motion::Retarget>(show->skeleton,d.rig.bind);
            if (!show->set.contacts.empty()) {
                d.arms=motion::Arms(d.rig.bind);
                d.twists=motion::Twists(d.rig.bind);
            }
            const auto root=s.actors.pose(d.rig.root);
            if (lead) {
                // A stage stays level on a slope.
                const auto ahead=camera::rotate(root.rotation,{0,0,1});
                center={root.position,camera::euler(0,std::atan2(ahead.x,ahead.z)*180/camera::pi,0)};
            }
            d.name=s.actors.prefab_of(s.game,d.rig.root);
            // A solo is danced where one stands, a formation around its middle.
            if (role.beside) d.base=motion::moved(center,motion::beside(row++));
            else if (lead || show->dancers.size()==1) d.base={root.position,lead?center.rotation:root.rotation};
            else d.base=center;
            if (lead) for (const auto &bone:d.rig.bind)
                if (bone.name=="Bip001_Head" || bone.name=="Bip001 Head") head=bone.position.y*d.rig.size;
            if (d.standIn>=0) {
                // The model stands where its dance begins, clear of others of
                // its kind. Its bones make up for the way.
                std::vector<Vec3> twins;
                for (const auto &other:s.dancers) if (ef::live::same_name(other.name,d.name)) twins.push_back(s.actors.pose(other.rig.root).position);
                const auto start=d.base.position+camera::rotate(d.base.rotation,opening(*show,d));
                d.aside=camera::rotate(inverse(d.base.rotation),motion::clear_of(start,twins)-d.base.position);
                s.troupe.place(s.game,size_t(d.standIn),{d.base.position+camera::rotate(d.base.rotation,d.aside),d.base.rotation});
            }
        } catch (const std::exception &e) {
            rules::take_back(animator);
            s.actors.release(s.game,d.rig);
            if (lead) {problem(s,e.what());dismiss(s);return false;}
            note(s,"dancer "+std::to_string(d.number)+" left out: "+e.what());
            continue;
        }
        if (show->dancers.empty()) {
            // A camera without a motion still needs its place.
            rules::take_back(animator);
            s.actors.release(s.game,d.rig);
            break;
        }
        s.actors.grow(s.game,d.rig,true);
        // The rest belongs to characters of the game.
        if (d.standIn<0) {
            if (s.idling && s.stopIdling && s.idling(d.rig.animation)) s.stopIdling(d.rig.animation,true);
            if (body) take_face(s,d,body->face,body->face);
            else take_face(s,d,part->expression(),*part->motion);
        }
        // A dance goes on without it.
        if (s.active.skirt) try {take_skirt(s,d);} catch (...) {note(s,"skirt unavailable: failed");}
        s.dancers.push_back(std::move(d));
    }
    s.headScale=head>0?std::clamp(head/(headUnits*unit),.5f,2.f):1.f;
    s.show=std::move(show);
    s.poses.resize(s.show->dancers.size());
    take_contacts(s);
    if (s.dancers.empty()) {
        // A camera without a motion.
        Dancer nobody;
        nobody.base=center;
        s.dancers.push_back(std::move(nobody));
    }
    s.center=motion::moved(center,s.spots[0]);
    std::vector<Placed> there;
    for (const auto &d:s.dancers) if (d.dances()) there.push_back({d.number,d.name,d.standIn>=0});
    s.clock.start(s.show->length,s.active.loop || s.show->set.loop);
    s.musicAsked=s.ending=s.paused=s.held=false;
    s.musicWait=s.running=0;
    s.weight=0;
    s.fade=s.active.fade;
    s.frame=-1;
    s.last=0;
    s.muteCheck=0;
    {
        std::lock_guard lock(s.guard);
        s.status.current=listed(s,s.show->set.id);
        s.status.problem.clear();
        s.cast=std::move(there);
    }
    if (!s.show->note.empty()) note(s,"set "+s.show->set.name+": "+s.show->note);
    s.starts.fetch_add(1,std::memory_order_relaxed);
    s.live=true;
    return true;
}

// Starts a performance, now or once its stand-ins are there.
void start(Module &s,std::shared_ptr<const motion::Performance> show) {
    finish(s,"replaced");
    dismiss(s);
    Cast cast;
    if (!choose(s,*show,cast)) return;
    std::vector<std::string> wanted;
    for (const auto &role:cast.roles) if (!role.standIn.empty()) wanted.push_back(role.standIn);
    if (wanted.empty()) {begin(s,std::move(show));return;}
    // Files are let go of also while a menu or a loading screen stops the
    // world. Without that it waits for the next tick.
    if (s.frameEntry) world::attach_paused(s.frameEntry,world::Dance);
    stand_ins::Look look;
    {
        actor::Rig rig;
        std::string why;
        if (s.actors.capture(s.game,cast.leader,rig,why) && !rig.renderers.empty()) look=s.troupe.look(rig.renderers[0].object);
        s.actors.release(s.game,rig);
    }
    s.troupe.call(s.game,wanted,look,GetTickCount64());
    s.waiting={std::move(show)};
}
// Begins once every stand-in stands or cannot come.
void wait(Module &s) {
    const auto now=s.scenes.read(s.game);
    if (now.away() || (now.fight && s.active.stopInFight)) {
        problem(s,"interrupted");
        return dismiss(s);
    }
    if (!s.troupe.settled()) return;
    auto next=std::exchange(s.waiting,{});
    begin(s,std::move(next.show));
}

double elapsed(int64_t &last) {
    LARGE_INTEGER now,frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const double dt=last?double(now.QuadPart-last)/double(frequency.QuadPart):0;
    last=now.QuadPart;
    return dt;
}
// Where everyone dances in this frame.
void arrange(Module &s,float step) {
    const auto goal=motion::moved(s.origin,s.spots[0]);
    motion::approach(s.center,goal,step);
    for (auto &d:s.dancers) if (d.dances()) {
        auto to=motion::moved(d.base,s.origin,goal,s.spots[size_t(d.number)]);
        // A character of the game stays where the game has it.
        const auto way=to.position-d.base.position;
        if (const float away=std::sqrt(camera::dot(way,way));d.standIn<0 && away>farthest) to.position=d.base.position+way*(farthest/away);
        const auto aside=to.position-(d.standIn<0?d.root.position:s.origin.position);
        if (s.active.ground && aside.x*aside.x+aside.z*aside.z>1e-4f) {
            const float lift=s.spots[0].y+s.spots[size_t(d.number)].y;
            const Vec3 at{to.position.x,to.position.y-lift,to.position.z},moved=at-d.probed;
            if (!d.settled || camera::dot(moved,moved)>1e-6f) {
                d.floor=s.grounds.below(s.game,at);
                d.probed=at;
            }
            if (d.floor) to.position.y=*d.floor+lift;
        }
        if (d.settled) motion::approach(d.place,to,step);
        else d.place=to;
        d.settled=true;
        if (d.standIn>=0) {
            const Transform stand{d.place.position+camera::rotate(d.place.rotation,d.aside),d.place.rotation};
            if (!same(stand,d.root)) {
                s.troupe.place(s.game,size_t(d.standIn),stand);
                d.root=s.actors.pose(d.rig.root);
            }
        }
        const auto off=d.place.position-d.root.position;
        s.actors.grow(s.game,d.rig,true,std::ceil(std::max(0.f,std::sqrt(camera::dot(off,off))-.01f)));
    }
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
        s.music.play(set.music,at,s.loud);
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

// The new poses against the parents, from one placement on, faded from the
// game's own.
void mix(Module &s,Dancer &d,size_t first,float w) {
    const auto count=d.placed.size();
    d.slots.resize(d.rig.bones.size(),-1);
    for (auto i=d.objects.size();i<count;++i) {
        d.objects.push_back(d.rig.bones[size_t(d.placed[i].bone)]);
        d.bones.emplace_back();
        d.written.emplace_back();
        d.slots[size_t(d.placed[i].bone)]=int(i);
    }
    for (size_t i=first;i<count;++i) {
        auto &bone=d.bones[i];
        Transform want{d.placed[i].position,d.placed[i].rotation};
        if (w<1 || !bone.valid) {
            // What the animator wrote this frame. A bone it leaves alone
            // still holds this module's last value instead.
            const auto live=s.actors.local(d.objects[i]);
            if (!bone.valid || !same(live,d.written[i])) bone.game=live;
            want.position=bone.game.position+(want.position-bone.game.position)*w;
            want.rotation=camera::slerp(bone.game.rotation,want.rotation,w);
        }
        d.written[i]=want;
        bone.valid=true;
    }
}

// Reads one more bone from the game, unless the motion moves it.
bool watch(Dancer &d,int bone) {
    if (d.slots[size_t(bone)]>=0 || std::find(d.watched.begin(),d.watched.end(),bone)!=d.watched.end()) return false;
    d.watched.push_back(bone);
    return true;
}
Loose *loose(Dancer &d,int bone) {
    const auto it=std::find_if(d.loose.begin(),d.loose.end(),[&](const Loose &l) {return l.bone==bone;});
    return it==d.loose.end()?nullptr:&*it;
}
// The pose of the whole body as it will be written.
void stand(Module &s,Dancer &d) {
    const auto parent=[&](int bone) {return d.rig.bind[size_t(bone)].parent;};
    if (d.figure.empty()) {
        d.figure=motion::Figure(d.rig.bind);
        // A converted performance can leave out bones between those it moves.
        // The game goes on with them.
        for (size_t i=1;i<d.slots.size();++i) {
            if (motion::body_part(motion::plain(d.rig.bind[i].name))) watch(d,int(i));
            if (d.slots[i]>=0) for (int p=parent(int(i));p>0;p=parent(p)) watch(d,p);
        }
    }
    while (d.asked.size()<d.watched.size()) {
        const int bone=d.watched[d.asked.size()];
        auto now=s.actors.local(d.rig.bones[size_t(bone)]);
        // What nobody animates still holds the last turn of this module.
        if (auto *l=loose(d,bone)) {
            if (!same(now,l->written)) l->game=now;
            now=l->game;
        }
        d.asked.push_back(now);
    }
    d.figure.begin();
    for (size_t i=0;i<d.slots.size();++i) if (d.slots[i]>=0) d.figure.local[i]=d.written[size_t(d.slots[i])];
    for (size_t k=0;k<d.watched.size();++k) if (const int bone=d.watched[k];d.slots[size_t(bone)]<0) {
        const auto *l=d.carried?loose(d,bone):nullptr;
        d.figure.local[size_t(bone)]=l?l->written:d.asked[k];
    }
    d.figure.settle();
}
// Takes over what was done to the figure since.
void carry(Dancer &d) {
    for (size_t i=0;i<d.slots.size();++i) if (d.slots[i]>=0) d.written[size_t(d.slots[i])]=d.figure.local[i];
    for (size_t k=0;k<d.watched.size();++k) if (const int bone=d.watched[k];d.slots[size_t(bone)]<0) {
        const auto &now=d.figure.local[size_t(bone)];
        auto *l=loose(d,bone);
        if (!l) {
            if (same(now,d.asked[k])) continue;
            l=&d.loose.emplace_back(Loose{bone,d.rig.bones[size_t(bone)],d.asked[k]});
        }
        l->written=now;
    }
    d.carried=true;
}
// Hands on their anchors. All bodies are posed before the first hand moves,
// so the order of the dancers does not matter.
void hold(Module &s) {
    struct Aim {Dancer *hand;bool left;motion::Arms::Goal goal;};
    std::vector<Aim> aims;
    std::vector<const Dancer *> standing;
    for (const auto &g:s.grips) {
        const auto &c=*g.contact;
        auto *hand=by_number(s,c.dancer),*goal=c.other?by_number(s,c.other):hand;
        const float weight=c.strength(s.clock.time)*presence(s);
        if (!hand || !goal || !(weight>0)) continue;
        // Anchors that the game moves, such as those of weapons.
        for (int i=g.bone;i>0;i=goal->rig.bind[size_t(i)].parent) if (watch(*goal,i)) std::erase(standing,goal);
        for (auto *d:{hand,goal}) if (std::find(standing.begin(),standing.end(),d)==standing.end()) {
            stand(s,*d);
            standing.push_back(d);
        }
        Transform anchor{s.center.position,s.center.rotation};
        if (g.bone>=0) {
            const auto i=size_t(g.bone);
            anchor.position=goal->root.position+camera::rotate(goal->root.rotation,goal->figure.position[i]*goal->rig.size);
            anchor.rotation=camera::normalize(goal->root.rotation*goal->figure.rotation[i]);
        }
        anchor.position=anchor.position+camera::rotate(anchor.rotation,c.offset);
        const auto back=inverse(hand->root.rotation);
        aims.push_back({hand,c.left,{camera::rotate(back,anchor.position-hand->root.position)*(1/hand->rig.size),
                                     camera::normalize(back*anchor.rotation*c.turn),weight,c.turns}});
    }
    if (aims.empty()) return;
    float missing=0;
    std::vector<motion::Arms::Goal> goals;
    for (auto &d:s.dancers) {
        if (std::none_of(aims.begin(),aims.end(),[&](const Aim &a) {return a.hand==&d;})) continue;
        d.twists.note(d.figure);
        for (const bool left:{true,false}) {
            goals.clear();
            for (const auto &a:aims) if (a.hand==&d && a.left==left) goals.push_back(a.goal);
            if (!goals.empty()) missing=std::max(missing,d.arms.reach(d.figure,left,goals)*d.rig.size);
        }
        d.figure.settle();
        d.twists.follow(d.figure);
        d.figure.settle();
        carry(d);
    }
    s.contacts.fetch_add(1,std::memory_order_relaxed);
    s.outOfReach.store(missing,std::memory_order_relaxed);
}

// What the mouse pulls, after everything that the motion asks for.
void give_way(Module &s,Dancer &d,float seconds) {
    d.puppet->step(seconds);
    stand(s,d);
    d.twists.note(d.figure);
    d.puppet->apply(d.figure,presence(s));
    d.figure.settle();
    d.twists.follow(d.figure);
    carry(d);
}

// Everything that depends on the time, once per frame, whichever hook comes
// first. May end the performance.
void advance(Module &s) {
    const auto frame=s.frameCount?s.frameCount():s.frame+1;
    if (frame==s.frame) return;
    s.frame=frame;
    double dt=std::min(elapsed(s.last),.25);
    s.running+=dt;
    const auto now=s.scenes.read(s.game);
    if (now.loading || now.video) return finish(s,"loading");
    if (now.cutscene || now.dialog) end(s,"story",.15f);
    if (now.fight && s.active.stopInFight) end(s,"fight",.15f);
    auto &lead=s.dancers[0];
    if (!s.show->dancers.empty()) {
        const auto there=[&](const Dancer &d) {return s.actors.exists(s.game,d.rig) && s.actors.shown(d.rig);};
        if (!there(lead)) return finish(s,"character gone");
        if (s.actors.main()!=lead.rig.entity) end(s,"another character",s.active.fade);
        if (s.active.stopOnMove && s.running>settleSeconds && s.actors.walking(lead.rig)) end(s,"moved",s.active.fade);
        for (size_t i=s.dancers.size();--i;) if (!there(s.dancers[i])) {
            leave(s,s.dancers[i]);
            s.dancers.erase(s.dancers.begin()+ptrdiff_t(i));
        }
    }
    // A stopped world holds the dance. The player's own pause does too.
    const bool still=s.paused || now.timeScale<=.001f;
    if (still!=s.held) {
        s.held=still;
        s.music.pause(still);
    }
    // Voices of a Mod are heard over the music.
    if (const float volume=s.active.volume*s.show->set.volume*sounds::duck();volume!=s.loud) s.music.volume(s.loud=volume);
    const float step=float(dt);
    if (s.ending) s.weight=s.fade>0?s.weight-step/s.fade:0;
    else if (s.weight<1) s.weight=s.fade>0?std::min(1.f,s.weight+step/s.fade):1;
    if (s.ending && s.weight<=0) return finish(s,s.lastStop);
    if (!still && !s.ending) {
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
    for (auto &d:s.dancers) if (d.dances()) d.root=s.actors.pose(d.rig.root);
    arrange(s,step);
    const double at=s.clock.time*motion::frameRate;
    if (s.show->camera && s.active.camera && !s.ending) {
        const auto view=motion::sample(*s.show->camera,at);
        const auto pose=motion::to_world(view,s.center,{unit,unit*s.headScale,unit*s.headScale*s.active.cameraDistance,
                                                         s.active.cameraHeight,s.active.cameraFov});
        camera::stage(&pose);
    } else camera::stage(nullptr);
    for (size_t i=0;i<s.poses.size();++i) if (const auto &solver=s.show->dancers[i].solver) solver->evaluate(at,s.poses[i]);
    const float w=presence(s);
    for (auto &d:s.dancers) {
        if (!d.dances()) continue;
        const auto &root=d.root;
        const auto back=inverse(root.rotation);
        // Either kind of motion puts the stage into its poses itself.
        const Transform stage{camera::rotate(back,d.place.position-root.position)*(1/d.rig.size),camera::normalize(back*d.place.rotation)};
        if (d.baked) d.baked->apply(s.clock.time,d.placed,stage);
        else d.map->apply(s.poses[d.part],d.placed,stage);
        const auto body=d.placed.size();
        // Nobody animates a stand-in. It has no other pose to fade to.
        mix(s,d,0,d.standIn<0?w:1);
        d.asked.clear();
        d.carried=false;
        // A rule takes a pose that is not its own for a new one of the game
        // and would turn the bone further in every frame.
        for (const auto &l:d.loose) if (same(s.actors.local(l.object),l.written)) s.actors.place(l.object,l.game);
        d.ruled=rules::pose(d.rig.animator,std::span(d.objects).first(body),std::span(d.written).first(body));
    }
    if (!s.grips.empty()) hold(s);
    for (auto &d:s.dancers) if (d.puppet && d.puppet->moving()) {
        give_way(s,d,still?0:step);
        d.ruled=true;
    }
    // A bone that was turned once follows the game again from here.
    for (auto &d:s.dancers) if (!d.loose.empty() && !d.carried) {
        stand(s,d);
        carry(d);
    }
    for (auto &d:s.dancers) if (d.skirt) {
        // Rules or the mouse may have moved the hips or the legs.
        if (d.ruled) stand(s,d);
        const auto body=d.placed.size();
        d.skirt->solve(d.ruled?d.figure.position:d.positions(),d.ruled?d.figure.rotation:d.rotations(),
                       camera::rotate(inverse(d.root.rotation),{0,-1,0}),still?0:step,s.active.skirtShape,d.placed);
        mix(s,d,body,d.standIn<0?w:1);
    }
    publish(s,s.paused?Status::Paused:Status::Playing);
}
void write(Module &s,const Dancer &d) {
    if (!d.dances()) return;
    for (size_t i=0;i<d.objects.size();++i) s.actors.place(d.objects[i],d.written[i]);
    for (const auto &l:d.loose) s.actors.place(l.object,l.written);
    s.writes.fetch_add(1,std::memory_order_relaxed);
}
// A managed exception must not unwind into the game's caller. One failure
// ends the performance: the next frame would only fail again.
template<class F> void guarded(Module &s,F work) {
    try {work();}
    catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        finish(s,"failed");
        dismiss(s);
    }
}

void obey(Module &s) {
    Order order;
    {
        std::lock_guard lock(s.guard);
        std::swap(order,s.order);
    }
    if (order.start) start(s,std::move(order.start));
    if (order.stop && s.waiting.show) dismiss(s);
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
void put(Module &s,size_t who,const motion::Spot &spot) {
    const auto next=motion::within(spot);
    std::lock_guard lock(s.guard);
    if (s.places[who]==next) return;
    s.places[who]=next;
    s.placesChanged=GetTickCount64();
    s.placeRevision.fetch_add(1,std::memory_order_release);
}
// Held keys move whoever is selected, while there is someone to see.
void shift(Module &s,unsigned held,unsigned pressed) {
    constexpr unsigned all=(1u<<Drag)-(1u<<PlaceNext);
    if (!(held&all) || !s.show) {s.lastKeys=0;return;}
    const float dt=float(std::min(elapsed(s.lastKeys),.1));
    if (pressed&1u<<PlaceNext) {
        auto next=s.dancers.end();
        for (auto it=s.dancers.begin();it!=s.dancers.end();++it)
            if (it->dances() && it->number>s.selected && (next==s.dancers.end() || it->number<next->number)) next=it;
        s.selected=next==s.dancers.end()?0:next->number;
        note(s,"place keys move "+(s.selected?"dancer "+std::to_string(s.selected)+" "+next->name:std::string("the stage")));
    }
    auto spot=s.spots[size_t(s.selected)];
    const auto way=[&](Key more,Key less) {return float((held>>more)&1)-float((held>>less)&1);};
    if (pressed&1u<<PlaceReset) spot={};
    spot.x+=way(PlaceRight,PlaceLeft)*placeSpeed*dt;
    spot.y+=way(PlaceUp,PlaceDown)*placeLift*dt;
    spot.z+=way(PlaceForward,PlaceBack)*placeSpeed*dt;
    spot.turn+=way(PlaceTurnRight,PlaceTurnLeft)*placeTurn*dt;
    put(s,size_t(s.selected),spot);
}
// Takes the part under the cursor when the key goes down, leads it in the
// plane of the picture and lets it swing back in the end.
void drag(Module &s,bool held,bool pressed) {
    auto *d=s.grab.number?by_number(s,s.grab.number):nullptr;
    if (!held) {
        if (d) d->puppet->release();
        s.grab={};
        return;
    }
    if (!s.show || (!pressed && !d) || !s.cursorLacks.empty()) return;
    const auto view=s.camera();
    if (!s.game.alive(view)) return;
    const auto ray=s.cursorRay(view,s.cursor());
    const auto into=[](const Dancer &who,Vec3 way) {return camera::rotate(inverse(who.root.rotation),way)*(1/who.rig.size);};
    if (d) {
        const auto ahead=camera::rotate(s.actors.pose(s.actors.root_of(view)).rotation,{0,0,1});
        const float deep=camera::dot(ray.direction,ahead);
        if (deep<.01f) return;
        const auto to=ray.origin+ray.direction*(camera::dot(s.grab.at-ray.origin,ahead)/deep);
        d->puppet->pull(s.grab.part,into(*d,to-s.grab.at));
        return;
    }
    float nearest=std::numeric_limits<float>::infinity();
    for (auto &who:s.dancers) if (who.dances() && !who.slots.empty()) {
        if (!who.puppet) {
            who.puppet=std::make_unique<motion::Puppet>(who.rig.bind);
            who.twists=motion::Twists(who.rig.bind);
        }
        stand(s,who);
        const auto way=into(who,ray.direction);
        const auto hit=who.puppet->pick(who.figure,{into(who,ray.origin-who.root.position),way*who.rig.size});
        if (!hit || hit.distance*who.rig.size>=nearest) continue;
        nearest=hit.distance*who.rig.size;
        s.grab={who.number,hit.part,ray.origin+ray.direction*nearest};
    }
}
void shortcuts(Module &s) {
    unsigned now{};
    if (std::any_of(s.active.keys.begin(),s.active.keys.end(),[](int k) {return k!=0;}) && focused())
        for (unsigned k=0;k<KeyCount;++k) if (s.active.keys[k] && (GetAsyncKeyState(s.active.keys[k])&0x8000)) now|=1u<<k;
    const unsigned pressed=now&~s.keys;
    s.keys=now;
    shift(s,now,pressed);
    if (s.active.keys[Drag]) drag(s,now&1u<<Drag,pressed&1u<<Drag);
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
void tick(void *manager,float) {
    auto &s=mod();
    if (manager) s.tick.hit();
    if (!on_main(s)) return;
    if (!s.troupe.empty()) {
        s.troupe.step(s.game,GetTickCount64());
        const auto &c=s.troupe.counts;
        const uint64_t counts[]={c.loads,c.copies,c.destroyed,c.released};
        for (size_t i=0;i<s.brought.size();++i) s.brought[i].store(counts[i],std::memory_order_relaxed);
    }
    // A frame that the game did not tick.
    if (!manager) return;
    guarded(s,[&] {
        bool reloaded{};
        if (const auto revision=s.revision.load(std::memory_order_acquire);revision!=s.applied) {
            std::lock_guard lock(s.guard);
            s.active=s.published;
            s.applied=revision;
        }
        if (const auto scripts=s.scripts.load(std::memory_order_acquire);scripts!=s.loaded) {
            s.loaded=scripts;
            reloaded=true;
        }
        // A reload leaves no copy of a model behind.
        if (reloaded && !s.troupe.actors().empty()) {
            if (s.waiting.show) problem(s,"reloaded");
            finish(s,"reload");
            dismiss(s);
        }
        shortcuts(s);
        if (const auto revision=s.placeRevision.load(std::memory_order_acquire);revision!=s.arranged) {
            std::lock_guard lock(s.guard);
            s.spots=s.places;
            s.arranged=revision;
        }
        obey(s);
        if (s.waiting.show) wait(s);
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
            const auto mine=[&](const Dancer &d) {return d.dances() && d.rig.solver==self;};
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

// The game poses every face in turn, those of passers-by included. It
// writes what a dancer's motion says over its own result.
void update_face(Object self,float dt,const void *method) {
    auto &s=mod();
    const auto find=[&] {
        const auto it=std::find_if(s.dancers.begin(),s.dancers.end(),[&](const Dancer &d) {return d.face.core==self;});
        return it==s.dancers.end()?nullptr:&*it;
    };
    auto *d=s.live.load(std::memory_order_relaxed) && on_main(s)?find():nullptr;
    if (d && s.active.face) try {s.faces.hold_blink(d->face);} catch (...) {drop_face(s,*d);}
    s.updateFace(self,dt,method);
    if (!d) return;
    guarded(s,[&] {advance(s);});
    // The performance may have ended just now.
    if (d=find();!d) return;
    try {
        s.faces.write(s.game,d->face,s.clock.time*motion::frameRate,s.active.face?presence(s):0);
        s.faceWrites.fetch_add(1,std::memory_order_relaxed);
    } catch (...) {drop_face(s,*d);}
}

template<class F> bool install(HMODULE game,Object method,F detour,F &original) {
    const auto target=entry(method,game);
    void *next{};
    if (!target || MH_CreateHook(target,reinterpret_cast<void *>(detour),&next)!=MH_OK) return false;
    original=reinterpret_cast<F>(next);
    if (MH_EnableHook(target)==MH_OK) return true;
    MH_RemoveHook(target);
    original=nullptr;
    return false;
}
// Only a performance with expressions needs this hook.
bool hook_faces(Module &s) {
    return s.updateFace || install(s.game.module,s.faces.updateInfo,&update_face,s.updateFace);
}
template<class F> void hook(Binder &b,Object klass,const char *name,std::initializer_list<Param> params,F detour,F &original,Probe *probe) {
    if (original) return;
    const Binder::Part part(b);
    Call<void(Object)> method; // for the lookup, whatever the parameters are
    if (!b.call(method,klass,name,Void,params)) return;
    if (!install(b.game,method.info,detour,original)) b.lack(std::string(name)+" hook");
    else if (probe) probe->hooked.store(true,std::memory_order_release);
}
bool discover(Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    s.actors.bind(b);
    s.scenes.bind(b);
    s.faces.bind(b);
    s.cloths.bind(b);
    s.grounds.bind(b);
    s.troupe.bind(b);
    {
        // Only dragging needs these.
        s.cursorLacks.clear();
        const auto needed=std::exchange(b.missing,&s.cursorLacks);
        const auto view=b.type("UnityEngine","Camera");
        b.call(s.camera,view,"get_main",Class,{},true);
        b.call(s.cursorRay,view,"ScreenPointToRay",ValueType,{{ValueType}});
        b.call(s.cursor,b.type("UnityEngine","Input"),"get_mousePosition",ValueType,{},true);
        b.missing=needed;
    }
    Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    {
        const Binder::Part part(b);
        const auto animation=b.type("Beyond.Gameplay.View","CharacterAnimationComponent");
        const auto music=b.type("Beyond.Gameplay.Audio","AudioMusicSystem");
        b.call(s.frameCount,b.type("UnityEngine","Time"),"get_frameCount",Int32,{},true);
        b.call(s.idling,animation,"IsPlayingSpIdlePerform",Boolean,{});
        b.call(s.stopIdling,animation,"ForceStopSpIdlePerform",Void,{{Boolean}});
        b.call(s.musicSystem,b.type("Beyond.Gameplay.Audio","AudioManager"),"get_music",Class,{});
        b.call(s.mute,music,"MuteMusic",Void,{{String}});
        b.call(s.unmute,music,"UnmuteMusic",Void,{{String}});
        s.audioManager=b.statics(b.type("Beyond.Gameplay","GameInstance"),"audioManager");
        Call<void(Object)> frame;
        b.call(frame,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
        s.frameEntry=entry(frame.info,b.game);
        // Nothing is hooked for a module that cannot work.
        if (part.needed->empty()) {
            hook(b,b.type("RootMotion.FinalIK","BipedIK"),"UpdateSolver",{},&update_solver,s.updateSolver,&s.solver);
            hook(b,b.type("BeyondDynamicBone","ClothManager"),"ClothUpdate",{},&cloth_update,s.clothUpdate,&s.cloth);
            hook(b,animation,"_DoPlaySpIdlePerform",{{String}},&play_idle,s.playIdle,nullptr);
        }
    }
    if (!b.missing->empty()) return false;
    if (!world::attach(entry(late.info,b.game),world::Dance,&tick)) {
        b.lack("TailLateTick hook");
        return false;
    }
    s.tick.hooked.store(true,std::memory_order_release);
    return true;
}
void claim(Settings &s,Key key,const Scripts &scripts,std::ostream &log) {
    if (!s.keys[key]) return;
    const auto &name=s.names[key];
    const auto &o=scripts.options();
    const auto &view=camera::published_settings();
    const bool taken=o.reloadKey==name || scripts.uses_single_key(name) || o.hudKey==name || o.modsKey==name || o.outlineKey==name ||
        o.captureKey==name || o.skipKey==name || o.perfKey==name || o.phoneKey==name || (view.present && view.enabled && std::count(view.keys.begin(),view.keys.end(),s.keys[key]));
    log<<"Motion "<<keyNames[key]<<(taken?" conflict key=":" key=")<<name<<'\n';
    if (taken) s.keys[key]=0;
}
}

namespace {
// Keeps the places the user chose. The rest of the file is not touched, and a
// file that does not read as settings is left alone.
void save_places(Module &s,bool now) {
    Places places;
    {
        std::lock_guard lock(s.guard);
        if (!s.placesChanged || (!now && GetTickCount64()-s.placesChanged<saveDelay)) return;
        places=s.places;
        s.placesChanged=0;
    }
    bool saved{};
    try {
        const auto path=s.base/"efmr-motion.ini";
        std::string text;
        std::error_code error;
        if (std::filesystem::exists(path,error)) {
            std::ifstream in(path,std::ios::binary);
            text.assign(std::istreambuf_iterator<char>(in),{});
        }
        saved=(text.empty() || parse_settings(text).valid) && replace_file(path,with_places(text,places));
    } catch (...) {}
    note(s,saved?"places saved":"places not saved: efmr-motion.ini");
}
}

void configure(const std::filesystem::path &base,const Scripts &scripts,std::ostream &log,bool reloaded) {
    auto &s=mod();
    s.base=base;
    save_places(s,true);
    auto next=read_settings(base,s.chosen);
    if (!next.valid) log<<"Motion settings unrecognised, keeping previous selection\n";
    s.chosen=next;
    for (unsigned k=0;k<KeyCount;++k) claim(next,Key(k),scripts,log);
    bool bound{};
    for (const int key:next.keys) bound|=key!=0;
    {
        std::lock_guard lock(s.guard);
        s.published=next;
        s.places=next.places;
    }
    s.placeRevision.fetch_add(1,std::memory_order_release);
    s.revision.fetch_add(1,std::memory_order_release);
    if (reloaded) s.scripts.fetch_add(1,std::memory_order_release);
    // Folders are read in the background, again every time. The indices
    // keep their meaning until the new list replaces the old one at once.
    const auto scan=++s.scans;
    std::error_code error;
    if (!next.enabled || !std::filesystem::is_directory(base/std::filesystem::path(std::u8string(next.folder.begin(),next.folder.end())),error)) {
        std::lock_guard lock(s.guard);
        s.scanned=true;
        replace(s,{});
        return;
    }
    std::thread([&s,scan,root=base/std::filesystem::path(std::u8string(next.folder.begin(),next.folder.end()))] {
        std::vector<std::string> problems;
        std::vector<motion::Set> sets;
        try {sets=motion::read_library(root,problems);} catch (const std::exception &e) {problems.push_back(e.what());}
        std::lock_guard lock(s.guard);
        // A later look at the folders may have been faster.
        if (s.scans.load()!=scan) return;
        replace(s,std::move(sets));
        s.problems=std::move(problems);
        s.scanned=true;
    }).detach();
    if (bound) s.link.request(true);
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
    auto out=s.status;
    out.cast=s.cast;
    out.places=s.places;
    return out;
}
bool place(uint32_t dancer,const motion::Spot &spot) {
    auto &s=mod();
    // Half a turn has two signs, so the angle is only checked for its size.
    const auto next=motion::within(spot);
    if (dancer>=s.places.size() || next.x!=spot.x || next.y!=spot.y || next.z!=spot.z || !(std::abs(spot.turn)<=360)) return false;
    put(s,dancer,next);
    return true;
}
bool live() {return mod().live.load(std::memory_order_relaxed);}
Stage stage() {
    auto &s=mod();
    if (!live()) return {};
    std::lock_guard lock(s.guard);
    const auto &now=s.status;
    if (now.phase!=Status::Playing && now.phase!=Status::Paused) return {};
    const bool known=now.current>=0 && size_t(now.current)<s.sets.size();
    return {known?s.sets[size_t(now.current)].id:std::string{},now.time,now.length,true};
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
    s.asked=true;
    std::thread([&s,ticket,set=std::move(set)] {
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

void on_frame() {
    auto &s=mod();
    ++s.frames;
    save_places(s,false);
    if (s.asked.exchange(false) && !s.link.ready()) {
        s.link.request(true);
        // The game is long past its launch: connect at once.
        if (s.frames>1800 && !s.link.nextAttempt) s.link.nextAttempt=1;
    }
    s.link.on_frame(s.game.api,s.game.fields,&discover);
    // Nothing will ever start in this version of the game. Say so.
    if (s.link.state.load()==engine::Link::Unavailable) {
        std::lock_guard lock(s.guard);
        if (s.status.phase!=Status::Loading) return;
        s.order={};
        s.status.phase=Status::Idle;
        s.status.problem="not available in this version of the game";
    }
}

void report(std::ostream &log) {
    auto &s=mod();
    Module::Snapshot now{s.link.state.load(),s.starts.load(),s.stops.load(),s.failures.load()};
    std::vector<std::string> problems,notes;
    size_t sets{};
    {
        std::lock_guard lock(s.guard);
        now.generation=s.generation;
        now.released=s.brought[3].load();
        now.problem=s.status.problem;
        sets=s.sets.size();
        std::swap(problems,s.problems);
        std::swap(notes,s.notes);
    }
    for (const auto &p:problems) log<<"Motion set left out: "<<p<<'\n';
    for (const auto &n:notes) log<<"Motion "<<n<<'\n';
    if (now==s.reported) return;
    s.reported=now;
    log<<"Motion "<<engine::label(now.state)<<" sets="<<sets<<" starts="<<now.starts<<" stops="<<now.stops
       <<" lastStop="<<s.lastStop.load()<<" writes="<<s.writes.load()<<" solversSkipped="<<s.skippedSolvers.load()
       <<" clothWrites="<<s.clothWrites.load()<<" faceWrites="<<s.faceWrites.load()<<" failures="<<now.failures;
    if (const auto loads=s.brought[0].load()) log<<" standIns="<<s.brought[1].load()-s.brought[2].load()<<" loaded="<<loads
        <<" copied="<<s.brought[1].load()<<" destroyed="<<s.brought[2].load()<<" released="<<s.brought[3].load();
    if (const auto held=s.contacts.load()) log<<" contactWrites="<<held<<" outOfReach="<<s.outOfReach.load()<<'m';
    if (!now.problem.empty()) log<<" problem=\""<<now.problem<<'"';
    // Written by the connecting thread before it publishes the state.
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    if (s.link.settled() && !s.note.empty()) log<<" ("<<s.note<<')';
    if (s.link.ready() && !s.grounds.lacks().empty()) log<<" ground unavailable: missing "<<s.grounds.lacks();
    if (s.link.ready() && !s.cursorLacks.empty()) log<<" drag unavailable: missing "<<s.cursorLacks;
    if (s.link.ready() && !s.troupe.lacks().empty()) log<<" stand-ins unavailable: missing "<<s.troupe.lacks();
    log<<std::endl;
}
}
