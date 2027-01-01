#include "effects.h"
#include "live_scene.h"
#include "node_pose.h"
#include "motion/retarget.h"
#include "world_tick.h"
#include "script/scripts.h"
#include <algorithm>
#include <ostream>

namespace ef::effects {
namespace {
using namespace il2cpp;
using engine::Call;
constexpr uint64_t lookInterval=250;
// A new attempt after one that ended at once must not become a storm.
constexpr uint64_t restInterval=500;
constexpr unsigned failureLimit=30;

// Beyond.ObjectPtr<EffectInstance>, which the game returns through memory
// of the caller. The number tells a reused instance from the one it was.
struct Reference {
    Object object{};
    uint32_t uid{},unused{};
};
struct Engine {
    Object manager{}; // the static field
    Call<Reference(Object,Object,Object,bool,camera::Vec3,Object,Object)> create;
    Call<uint32_t(Object)> uid;
    Call<bool(Object)> pooled,valid;
    Call<int32_t(Object)> loading; // EffectLoadState: 0 loading, 1 loaded, 2 failed
    Call<void(Object,bool,bool)> finish;
};
// One rule's effect.
struct Held {
    Weak instance{},bone{};
    uint32_t uid{};
    Object root{};      // of the model it hangs on, compared only
    uint64_t next{};    // when to try again
    bool spent{};       // had its turn, or cannot work
};
// A character on screen, as the last look found it.
struct Model {Object root{};std::string name;bool leader{};};
struct Module {
    uid::UnityApi unity;
    Fields fields;
    engine::Link link;
    engine::Notes notes;
    live::Access scene;
    live::Squad squad;
    live::Displays displays;
    Call<Object()> leader;
    Call<Object(Object)> model,objectTransform;
    Call<int32_t(Object)> childCount;
    Call<Object(Object,int32_t)> child;
    Call<void(Object,float)> late;
    Engine api;
    bool menus{},pausedFrames{};
    std::atomic<bool> broken{};
    // Published by the render thread under guard.
    std::mutex guard;
    std::vector<EngineEffect> publishedRules;
    std::vector<EngineEffectValue> publishedValues;
    unsigned publishedLayout{};
    std::atomic<unsigned> revision{};
    // Render thread only.
    bool dirty{},hidden{};
    uint64_t seen{};
    size_t ruleCount{};
    // Main thread only.
    unsigned applied{},layout{},failing{};
    std::vector<EngineEffect> rules;
    std::vector<EngineEffectValue> values;
    std::vector<Held> held;
    std::vector<Model> models;
    uint64_t nextLook{};
    bool any{},loading{};
    // Report.
    std::atomic<unsigned> active{},playing{};
    std::atomic<uint64_t> started{},ended{},failures{};
    struct Snapshot {
        int state{};
        size_t rules{};
        unsigned active{},playing{};
        uint64_t started{},ended{},failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}

// The effect that was asked for, not a later user of the same object. A
// change of scene destroys effects without a word.
Object current(Module &s,const Held &h) {
    const auto o=h.instance?s.unity.gchandle_get_target(h.instance):nullptr;
    if (!o || s.api.uid(o)!=h.uid || s.api.pooled(o)) return nullptr;
    return s.api.loading(o)==0 || s.api.valid(o)?o:nullptr;
}
// With the fading that the effect itself brings along.
void end(Module &s,Held &h) {
    if (const auto o=current(s,h)) {
        s.api.finish(o,false,true);
        s.ended.fetch_add(1,std::memory_order_relaxed);
    }
    s.scene.drop(h.instance);
    s.scene.drop(h.bone);
    h.root=nullptr;
}

void look(Module &s) {
    std::vector<Model> found;
    const auto add=[&](Object root,bool leader) {
        if (!s.scene.alive(root)) return;
        const auto known=std::find_if(s.models.begin(),s.models.end(),[&](const Model &m) {return m.root==root;});
        found.push_back({root,known==s.models.end()?live::prefab_name(s.scene.name_of(root)):known->name,leader});
    };
    const auto entity=s.leader?s.leader():nullptr;
    const auto own=entity?s.squad.model(entity):nullptr;
    s.loading=s.squad.visit([&](Object com) {
        if (const auto go=s.model(com);s.scene.alive(go)) add(s.objectTransform(go),com==own);
    })==live::Squad::Loading;
    if (s.menus) s.displays.visit(s.scene,[&](Object display) {
        if (s.scene.activeInHierarchy(s.scene.gameObject(display))) add(s.scene.transform(display),false);
    });
    s.models=std::move(found);
}
// The prefab is the model itself or sits right below it.
Object prefab(const Module &s,const Model &m,const std::string &wanted) {
    if (wanted.empty() || live::same_name(m.name,wanted)) return m.root;
    const auto n=std::min(s.childCount(m.root),64);
    for (int32_t i=0;i<n;++i)
        if (const auto c=s.child(m.root,i);c && live::same_name(live::prefab_name(s.scene.name_of(c)),wanted)) return c;
    return nullptr;
}
// Bones are known by their plain name: case, blanks and lines do not count.
Object bone(const Module &s,Object root,const std::string &wanted) {
    if (wanted.empty()) return root;
    const auto name=motion::plain(wanted);
    std::vector<Object> nodes{root};
    for (size_t i=0;i<nodes.size();++i) {
        if (motion::plain(s.scene.name_of(nodes[i]))==name) return nodes[i];
        for (int32_t c=0;c<s.childCount(nodes[i]) && nodes.size()<4096;++c) nodes.push_back(s.child(nodes[i],c));
    }
    return nullptr;
}

void start(Module &s,const EngineEffect &rule,const EngineEffectValue &value,Held &h) {
    Object manager{};
    s.fields.field_static_get_value(s.api.manager,&manager);
    if (!manager) return;
    for (const auto &m:s.models) {
        if (rule.model.empty() && !m.leader) continue;
        const auto base=prefab(s,m,rule.model);
        const auto at=base?bone(s,base,rule.bone):nullptr;
        if (!at) continue;
        // The game's own callers pass no scale and no clock either: the
        // effect then keeps its size and runs on the world's time.
        const auto made=s.api.create(manager,s.unity.string_new(rule.effect.c_str()),at,rule.rotation,
            {value.offset[0],value.offset[1],value.offset[2]},nullptr,nullptr);
        if (!made.object) {
            s.notes.add("Effects "+rule.source+" ["+rule.section+"]: the game made no "+rule.effect);
            h.spent=true;
            return;
        }
        s.scene.watch(h.instance,made.object);
        s.scene.watch(h.bone,at);
        h.uid=made.uid;
        h.root=m.root;
        s.started.fetch_add(1,std::memory_order_relaxed);
        return;
    }
}

void work(Module &s) {
    const auto now=GetTickCount64();
    if (s.any && now>=s.nextLook) {
        s.nextLook=now+lookInterval;
        look(s);
    }
    unsigned playing=0;
    for (size_t i=0;i<s.rules.size();++i) {
        const auto &rule=s.rules[i];
        const auto &value=s.values[i];
        auto &h=s.held[i];
        if (h.instance) {
            const auto o=current(s,h);
            if (o && value.active && s.api.loading(o)==2) {
                s.notes.add("Effects "+rule.source+" ["+rule.section+"]: the game cannot load "+rule.effect);
                end(s,h);
                h.spent=true;
                continue;
            }
            const auto model=std::find_if(s.models.begin(),s.models.end(),[&](const Model &m) {return m.root==h.root;});
            const bool there=s.scene.target(h.bone) &&
                // While a squad loads, its members keep what they have.
                (model!=s.models.end()?!rule.model.empty() || model->leader:s.loading);
            if (o && value.active && there) {++playing;continue;}
            end(s,h);
            h.next=now+restInterval;
            // An effect that ran to its end had its turn.
            if (!o && there && value.active) h.spent=!rule.repeat;
        }
        if (!value.active) {
            h.spent=false;
            h.next=0;
        } else if (!h.spent && now>=h.next) {
            h.next=now+lookInterval;
            start(s,rule,value,h);
            playing+=h.instance!=0;
        }
    }
    s.playing.store(playing,std::memory_order_relaxed);
}

void take(Module &s,unsigned revision) {
    std::lock_guard lock(s.guard);
    if (s.layout!=s.publishedLayout) {
        s.layout=s.publishedLayout;
        // A reload ends everything. What is still wanted starts anew.
        for (auto &h:s.held) end(s,h);
        s.held.assign(s.publishedRules.size(),{});
        s.rules=s.publishedRules;
        s.models.clear();
        s.displays.reset(s.scene);
        s.nextLook=0;
        s.failing=0;
    }
    s.values=s.publishedValues;
    s.applied=revision;
    const auto count=std::count_if(s.values.begin(),s.values.end(),[](const auto &v) {return v.active;});
    s.active.store(unsigned(count),std::memory_order_relaxed);
    s.any=count!=0;
}
void tick(void *,float) {
    auto &s=mod();
    if (!s.link.on_main() || s.broken.load(std::memory_order_relaxed)) return;
    const auto revision=s.revision.load(std::memory_order_acquire);
    if (revision==s.applied && !s.any) return;
    // A managed exception must not unwind into the game's caller.
    try {
        if (revision!=s.applied) take(s,revision);
        work(s);
        s.failing=0;
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        if (++s.failing<failureLimit) return;
        s.broken=true;
        s.notes.add("Effects stopped after repeated failures");
    }
}

void display_awake(Object self) {
    auto &s=mod();
    // Without rules nothing is kept. The next ones start with a search.
    if (!self || s.rules.empty() || !s.link.on_main()) return;
    try {s.displays.awake(s.scene,self);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}

bool discover(engine::Binder &b) {
    auto &s=mod();
    const auto gameObject=b.type("UnityEngine","GameObject"),transform=b.type("UnityEngine","Transform");
    const auto manager=b.type("Beyond.Gameplay","EffectManager"),instance=b.type("Beyond.Gameplay","EffectInstance");
    s.scene.bind(b);
    s.squad.bind(b);
    b.call(s.leader,b.type("Beyond.Gameplay.Core","PlayerController"),"GetMainCharacter",Class,{},true);
    b.call(s.model,b.type("Beyond.Gameplay.View","BaseModelComponent"),"get_model",Class,{});
    b.call(s.objectTransform,gameObject,"get_transform",Class,{});
    b.call(s.childCount,transform,"get_childCount",Int32,{});
    b.call(s.child,transform,"GetChild",Class,{{Int32}});
    s.api.manager=b.statics(b.type("Beyond.Gameplay","GameInstance"),"effectManager");
    b.call(s.api.create,manager,"CreateEffectOnTransformWithOffset",GenericInst,
        {{String},{Class},{Boolean},{ValueType},{Class},{Class}});
    b.call(s.api.uid,instance,"get_instanceUid",9,{});
    b.call(s.api.pooled,instance,"get_inPool",Boolean,{});
    b.call(s.api.valid,instance,"get_isValid",Boolean,{});
    b.call(s.api.loading,instance,"get_loadState",ValueType,{});
    b.call(s.api.finish,instance,"Finish",Void,{{Boolean},{Boolean}});
    b.call(s.late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (!b.missing->empty()) return false;
    // Menus are a part of their own: without them the squad still works.
    std::string lacking;
    b.missing=&lacking;
    s.menus=s.displays.bind(b,models::Effects,&display_awake);
    if (!s.menus) s.notes.add("Effects without menu characters: "+lacking);
    Call<void(Object)> update;
    b.call(update,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    if (!world::attach(reinterpret_cast<void *>(s.late.fn),world::Effects,&tick)) {
        s.link.missing="TailLateTick hook";
        return false;
    }
    s.pausedFrames=world::attach_paused(reinterpret_cast<void *>(update.fn),world::Effects);
    return true;
}
}

void configure(const Scripts &scripts,std::ostream &log) {
    auto &s=mod();
    const auto before=s.ruleCount;
    s.ruleCount=scripts.engine().effects.size();
    if (!before && !s.ruleCount) return;
    log<<"Effects sections="<<s.ruleCount<<'\n';
    s.notes.clear();
    s.dirty=true;
    s.broken=false;
    s.link.request(s.ruleCount!=0);
    // Without sections nothing publishes again: end what still plays.
    if (!s.ruleCount) publish(scripts,false);
}
void publish(const Scripts &scripts,bool hidden) {
    auto &s=mod();
    if (!s.dirty && !s.ruleCount) return;
    const auto &state=scripts.engine();
    if (!s.dirty && state.effectRevision==s.seen && hidden==s.hidden) return;
    {
        std::lock_guard lock(s.guard);
        if (s.dirty) {
            s.publishedRules=state.effects;
            ++s.publishedLayout;
        }
        s.publishedValues=state.effectValues;
        if (hidden) for (auto &v:s.publishedValues) v.active=false;
    }
    s.dirty=false;
    s.hidden=hidden;
    s.seen=state.effectRevision;
    s.revision.fetch_add(1,std::memory_order_release);
}
void on_frame() {
    auto &s=mod();
    s.link.on_frame(s.unity,s.fields,&discover);
}
void report(std::ostream &log) {
    auto &s=mod();
    s.notes.write(log);
    const Module::Snapshot now{s.link.state.load(),s.ruleCount,s.active.load(),s.playing.load(),
        s.started.load(),s.ended.load(),s.failures.load()};
    if (now==s.reported) return;
    s.reported=now;
    log<<"Effects "<<engine::label(now.state)<<" sections="<<now.rules<<" active="<<now.active<<" playing="<<now.playing
       <<" started="<<now.started<<" ended="<<now.ended<<" failures="<<now.failures;
    if (s.link.ready()) log<<" menus="<<s.menus<<" pausedFrames="<<s.pausedFrames;
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    log<<std::endl;
}
}
