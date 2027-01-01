#include "cloth_tune.h"
#include "actor_rig.h"
#include "cloth_settings.h"
#include "dance.h"
#include "engine_link.h"
#include "world_tick.h"
#include "motion/retarget.h"
#include <algorithm>
#include <atomic>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <ostream>

namespace ef::cloth {
namespace {
using namespace il2cpp;
using engine::Call;
// Ticks between looks at the squad. A new character waits half a second.
constexpr int lookTicks=30;

// A number inside the serialized data of a cloth, by the fields that lead
// to it. Offsets come from the objects themselves, because their classes
// are nested and cannot be looked up by name.
struct Spot {
    Value value;
    std::initializer_list<const char *> path;
    // A switch next to the number, without which it does nothing.
    const char *use{};
};
const Spot spots[]={
    {Gravity,{"gravity"}},{Damping,{"damping","value"}},
    {Stiffness,{"angleRestorationConstraint","stiffness","value"}},{Limit,{"angleLimitConstraint","limitAngle","value"}},
    {Distance,{"motionConstraint","maxDistance","value"}},{Inertia,{"inertiaConstraint","worldInertia"}},
    {Inertia,{"inertiaConstraint","localInertia"}},{Wind,{"wind","influence"}},{Radius,{"radius","value"}},
    {Weight,{"blendWeight"}},{Speed,{"inertiaConstraint","particleSpeedLimit","value"},"use"}
};
constexpr size_t spotCount=std::size(spots);

struct Cloth {
    Object object{};
    Weak handle{};
    size_t group{};
    std::array<Held,spotCount> held;
    std::array<std::optional<bool>,spotCount> used; // what the game's switch said
};
struct Route {
    enum State { Unknown, Known, Missing } state{};
    std::vector<size_t> steps;
    size_t use=SIZE_MAX;
};
struct Module {
    engine::Live game;
    engine::Link link;
    actor::Engine actors;
    Call<Object(Object)> animation,name;
    Call<void(Object)> changed;
    Object owner{}; // the class with the two lists
    size_t dynamic=SIZE_MAX,fixed=SIZE_MAX,data=SIZE_MAX,roots=SIZE_MAX;
    std::atomic<bool> wanted{};
    // What the skeleton lookup lacks without harm to this module.
    std::string note;

    // Shared under guard.
    std::mutex guard;
    std::shared_ptr<const Settings> published=std::make_shared<Settings>();
    std::string lacks;

    // Main thread only.
    std::shared_ptr<const Settings> active=published;
    std::vector<Cloth> cloths;
    std::array<Route,spotCount> routes;
    int wait{};

    std::atomic<uint64_t> writes{},restores{},failures{};
    std::atomic<unsigned> held{},seen{};

    // Render thread only.
    Settings chosen;
    struct Snapshot {
        int state{};
        bool enabled{};
        unsigned held{};
        uint64_t failures{};
        std::string lacks;
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
std::atomic<Module *> made{};

struct Place {float *number{};bool *use{};};
// Null when this version of the game keeps the number elsewhere. The way
// is looked up once, as every cloth has the same classes.
Place find(Module &s,Object from,size_t index) {
    const auto &spot=spots[index];
    auto &route=s.routes[index];
    if (route.state==Route::Unknown) {
        auto at=from;
        for (const char *step:spot.path) {
            // An object without this part says nothing about the class.
            if (!at) {route.steps.clear();return {};}
            const auto klass=s.game.object_class(at);
            const auto field=s.game.fields.class_get_field_from_name(klass,step);
            const bool last=route.steps.size()+1==spot.path.size();
            const auto other=last && spot.use?s.game.fields.class_get_field_from_name(klass,spot.use):nullptr;
            if (!field || (last && (s.game.api.type_get_type(s.game.fields.field_get_type(field))!=Float || (spot.use && !other)))) {
                route.state=Route::Missing;
                return {};
            }
            route.steps.push_back(s.game.fields.field_get_offset(field));
            if (other) route.use=s.game.fields.field_get_offset(other);
            if (!last) at=engine::field(at,route.steps.back());
        }
        route.state=Route::Known;
    }
    if (route.state==Route::Missing) return {};
    for (size_t i=0;from && i+1<route.steps.size();++i) from=engine::field(from,route.steps[i]);
    if (!from) return {};
    const auto bytes=static_cast<char *>(from);
    return {reinterpret_cast<float *>(bytes+route.steps.back()),route.use==SIZE_MAX?nullptr:reinterpret_cast<bool *>(bytes+route.use)};
}
void lack(Module &s,const Spot &spot) {
    std::string name;
    for (const char *step:spot.path) name+=(name.empty()?"":".")+std::string(step);
    std::lock_guard lock(s.guard);
    if (s.lacks.find(name)==s.lacks.npos) s.lacks+=(s.lacks.empty()?"":",")+name;
}
void apply(Module &s,Cloth &c,const Group &group) {
    const auto serialized=engine::field(c.object,s.data);
    bool fresh=false;
    for (size_t i=0;i<spotCount;++i) {
        const auto &setting=group.values[spots[i].value];
        if (!setting) continue;
        const auto p=find(s,serialized,i);
        if (!p.number) {
            if (s.routes[i].state==Route::Missing) lack(s,spots[i]);
            continue;
        }
        const float now=*p.number,want=c.held[i].take(now,spots[i].value,*setting);
        if (want!=now) {*p.number=want;fresh=true;}
        if (p.use && !*p.use) {
            c.used[i]=false;
            *p.use=true;
            fresh=true;
        }
    }
    if (!fresh) return;
    s.changed(c.object);
    s.writes.fetch_add(1,std::memory_order_relaxed);
}
void restore(Module &s,Cloth &c) {
    if (s.game.alive(c.object)) {
        const auto serialized=engine::field(c.object,s.data);
        bool fresh=false;
        for (size_t i=0;i<spotCount;++i) {
            if (!c.held[i].taken) continue;
            const auto p=find(s,serialized,i);
            if (!p.number) continue;
            if (const auto game=c.held[i].leave(*p.number)) {*p.number=*game;fresh=true;}
            if (p.use && c.used[i]) {*p.use=*c.used[i];fresh=true;}
        }
        if (fresh) {
            s.changed(c.object);
            s.restores.fetch_add(1,std::memory_order_relaxed);
        }
    }
    s.game.api.gchandle_free(c.handle);
}
// One cloth that cannot be handed back must not keep the others.
void drop(Module &s,Cloth &c) {
    try {restore(s,c);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}
std::vector<std::string> root_names(Module &s,Object cloth) {
    std::vector<Object> bones;
    const auto serialized=engine::field(cloth,s.data);
    if (serialized) s.game.append(engine::field(serialized,s.roots),bones);
    std::vector<std::string> out;
    for (const auto bone:bones) if (s.game.alive(bone)) out.push_back(motion::plain(s.game.text(s.name(bone))));
    return out;
}
// The lists belong to one kind of animation component only.
bool listed(const Module &s,Object component) {
    for (auto k=component?s.game.object_class(component):nullptr;k;k=s.game.api.class_get_parent(k)) if (k==s.owner) return true;
    return false;
}
void look(Module &s) {
    std::array<Object,4> squad{};
    // While the squad loads its cloth stays as it is.
    if (!s.actors.members(s.game,squad)) return;
    std::vector<Object> present;
    for (const auto member:squad) {
        const auto own=member?s.animation(member):nullptr;
        if (!listed(s,own)) continue;
        for (const auto list:{s.dynamic,s.fixed}) s.game.append(engine::field(own,list),present);
    }
    s.seen.store(unsigned(present.size()),std::memory_order_relaxed);
    std::erase_if(s.cloths,[&](Cloth &c) {
        if (std::find(present.begin(),present.end(),c.object)!=present.end() && s.game.alive(c.object)) return false;
        drop(s,c);
        return true;
    });
    for (const auto object:present) {
        if (!s.game.alive(object)) continue;
        auto it=std::find_if(s.cloths.begin(),s.cloths.end(),[&](const Cloth &c) {return c.object==object;});
        if (it==s.cloths.end()) {
            const auto *group=s.active->find(root_names(s,object));
            // Kept as well, so its names are read once.
            s.cloths.push_back({object,s.game.keep(object,false),group?size_t(group-s.active->groups.data()):SIZE_MAX});
            it=s.cloths.end()-1;
        }
        if (it->group!=SIZE_MAX) apply(s,*it,s.active->groups[it->group]);
    }
    s.held.store(unsigned(std::count_if(s.cloths.begin(),s.cloths.end(),[](const Cloth &c) {return c.group!=SIZE_MAX;})),std::memory_order_relaxed);
}
void clear(Module &s) {
    for (auto &c:s.cloths) drop(s,c);
    s.cloths.clear();
    s.held.store(0,std::memory_order_relaxed);
}
void tick(void *,float) {
    auto &s=mod();
    if (!s.wanted.load(std::memory_order_relaxed) || !s.link.on_main() || s.wait-->0) return;
    s.wait=lookTicks;
    try {
        {
            std::shared_ptr<const Settings> next;
            {
                std::lock_guard lock(s.guard);
                next=s.published;
            }
            if (next!=s.active) {
                clear(s);
                s.active=std::move(next);
            }
        }
        if (s.active->active() && (!s.active->motionOnly || dance::live())) return look(s);
        clear(s);
        if (!s.active->active()) s.wanted.store(false,std::memory_order_relaxed);
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
    }
}
bool discover(engine::Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    s.actors.bind(b);
    const auto cloth=b.type("BeyondDynamicBone","BeyondBoneCloth");
    s.owner=b.type("Beyond.Gameplay.View","CharacterAnimationComponent");
    b.call(s.animation,b.type("Beyond.Gameplay.Core","Entity"),"get_animatorCom",Class,{});
    b.call(s.name,b.type("UnityEngine","Object"),"get_name",String,{});
    b.call(s.changed,cloth,"SetParameterChange",Void,{});
    s.dynamic=b.offset(s.owner,"m_boneCloths");
    s.fixed=b.offset(s.owner,"m_boneClothsStatic");
    s.data=b.offset(cloth,"serializeData");
    s.roots=b.offset(b.type("BeyondDynamicBone","ClothSerializeData"),"rootBones");
    engine::Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{il2cpp::Float}});
    if (b.missing->empty() && !world::attach(reinterpret_cast<void *>(late.fn),world::Cloth,&tick)) b.lack("TailLateTick hook");
    return b.missing->empty();
}
}

void configure(const std::filesystem::path &base,std::ostream &log) {
    auto *m=made.load();
    auto next=read_settings(base,m?m->chosen:Settings{});
    if (!next.valid) log<<"Cloth settings unrecognised, keeping previous selection\n";
    if (!m && !next.active()) return;
    auto &s=mod();
    made.store(&s);
    s.chosen=std::move(next);
    {
        // F10 always hands the cloth back and starts over, also with the
        // same file.
        std::lock_guard lock(s.guard);
        s.published=std::make_shared<Settings>(s.chosen);
        s.lacks.clear();
    }
    s.wanted.store(true,std::memory_order_relaxed);
    s.link.request(s.chosen.active());
}
void on_frame() {
    if (auto *s=made.load()) s->link.on_frame(s->game.api,s->game.fields,&discover);
}
void report(std::ostream &log) {
    auto *m=made.load();
    if (!m) return;
    auto &s=*m;
    Module::Snapshot now{s.link.state.load(),s.chosen.active(),s.held.load(),s.failures.load(),{}};
    {
        std::lock_guard lock(s.guard);
        now.lacks=s.lacks;
    }
    if (now==s.reported) return;
    s.reported=now;
    log<<"Cloth "<<(now.enabled?engine::label(now.state):"off")<<" groups="<<s.chosen.groups.size()<<" cloths="<<s.seen.load()
       <<" changed="<<now.held<<" writes="<<s.writes.load()<<" restores="<<s.restores.load()<<" failures="<<now.failures;
    if (s.link.settled() && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    if (!now.lacks.empty()) log<<" unknown="<<now.lacks;
    log<<std::endl;
}
}
