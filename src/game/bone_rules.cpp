#include "bone_rules.h"
#include "actor_rig.h"
#include "live_scene.h"
#include "world_tick.h"
#include "motion/bone_rules.h"
#include "script/scripts.h"
#include <algorithm>
#include <ostream>
#include <unordered_set>
#include <utility>

namespace ef::rules {
namespace {
using namespace il2cpp;
using engine::Binder;
using engine::Call;
using motion::RuleRig;
constexpr uint64_t scanInterval=250;
// A model can still be assembled when it is first seen.
constexpr unsigned attempts=8;
// Ticks in a row that may fail before the module gives up.
constexpr unsigned failureLimit=30;

struct Model {
    Weak animator{};
    Object seen{};
    bool squad{},present{},lent{};
    unsigned tries{};
    actor::Rig rig; // holds the bones that the rules name
    RuleRig rules;
};
struct Module {
    engine::Live game;
    engine::Link link;
    engine::Notes notes;
    actor::Engine actors;
    live::Access scene;
    live::Displays displays;
    bool menus{},pausedFrames{};
    // Repeated failures ended the module until the next reload.
    std::atomic<bool> broken{};
    // Published by the render thread under guard.
    std::mutex guard;
    std::vector<EngineBoneRule> publishedRules;
    std::vector<size_t> publishedOrder;
    std::vector<RuleRig::Value> publishedValues;
    std::vector<char> runs; // by rule: it has a place in the order
    unsigned publishedLayout{};
    std::atomic<unsigned> revision{};
    // Render thread only.
    bool dirty{},hidden{};
    uint64_t seen{};
    size_t ruleCount{},looped{};
    // Main thread only.
    unsigned applied{},layout{};
    std::vector<EngineBoneRule> rules;
    std::vector<size_t> order; // of those that can run
    std::vector<RuleRig::Value> values;
    bool any{};
    unsigned failing{};
    uint64_t nextScan{};
    std::vector<Model> models;
    RuleRig::Ops ops;
    // Report.
    std::atomic<unsigned> liveRules{},modelCount{},bound{};
    std::atomic<uint64_t> writes{},failures{};
    struct Snapshot {
        int state{};
        size_t rules{};
        unsigned live{},models{},bound{};
        uint64_t failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
// Set with the first section, so that a dancer costs nothing before.
std::atomic<bool> used{};

bool held(const Module &s,const Model &m) {return s.game.api.gchandle_get_target(m.animator)==m.seen && s.game.alive(m.seen);}
void hand_back(Module &s,Model &m) {
    if (m.rules.size() && s.actors.exists(s.game,m.rig)) m.rules.release(s.ops);
}
void forget(Module &s,Model &m) {
    if (m.animator) s.game.api.gchandle_free(m.animator);
    m.animator=0;
    s.actors.release(s.game,m.rig);
    m.rules={};
}

void bind(Module &s,Model &m) {
    const bool last=++m.tries==attempts;
    const auto root=s.actors.root_of(m.seen);
    std::vector<size_t> mine;
    std::unordered_set<std::string> names;
    for (const auto i:s.order) {
        const auto &rule=s.rules[i];
        if (!s.actors.instance_of(s.game,root,rule.model)) continue;
        mine.push_back(i);
        names.insert(motion::plain(rule.rule.source));
        names.insert(motion::plain(rule.rule.target));
    }
    if (m.tries==1) s.notes.add("Bone rules model "+s.actors.prefab_of(s.game,root)+" rules="+std::to_string(mine.size()));
    if (mine.empty()) {m.tries=attempts;return;}
    std::string why;
    if (!s.actors.capture_model(s.game,m.seen,m.rig,why,false,&names,true)) {
        if (last) s.notes.add("Bone rules model "+s.actors.prefab_of(s.game,root)+": "+why);
        return;
    }
    RuleRig next;
    for (const auto i:mine) if (!next.add(i,s.rules[i].rule,m.rig.bind,m.rig.bones,why) && last)
        s.notes.add("Bone rules "+s.rules[i].source+" ["+s.rules[i].section+"]: "+why);
    // Parts that come later may bring the missing bones.
    if (next.size()!=mine.size() && !last) return;
    m.rules=std::move(next);
    m.tries=attempts;
}

Model *find(Module &s,Object animator) {
    const auto it=std::find_if(s.models.begin(),s.models.end(),[&](const Model &m) {return m.seen==animator && held(s,m);});
    return it==s.models.end()?nullptr:&*it;
}
Model *see(Module &s,Object animator,bool squad) {
    if (!s.game.alive(animator)) return nullptr;
    auto *m=find(s,animator);
    if (!m) {
        m=&s.models.emplace_back();
        m->animator=s.game.api.gchandle_new_weakref(animator,false);
        m->seen=animator;
    }
    m->squad=squad;
    m->present=true;
    return m;
}
void scan(Module &s) {
    std::array<Object,4> squad{};
    // While a squad loads, its members keep what they have.
    const bool loading=!s.actors.members(s.game,squad);
    if (!loading) for (const auto member:squad) if (member) see(s,s.actors.animator_of(member),true);
    if (s.menus) s.displays.visit(s.scene,[&](Object display) {
        const auto object=s.scene.gameObject(display);
        if (s.scene.activeInHierarchy(object)) see(s,s.actors.animator_in(object),false);
    });
    unsigned bound=0;
    std::erase_if(s.models,[&](Model &m) {
        const bool present=std::exchange(m.present,false) || m.lent;
        if (!held(s,m) || !(present || (loading && m.squad))) {
            hand_back(s,m);
            forget(s,m);
            return true;
        }
        if (m.tries<attempts) bind(s,m);
        bound+=unsigned(m.rules.size());
        return false;
    });
    s.modelCount.store(unsigned(s.models.size()),std::memory_order_relaxed);
    s.bound.store(bound,std::memory_order_relaxed);
}

void take(Module &s,unsigned revision) {
    std::lock_guard lock(s.guard);
    if (s.layout!=s.publishedLayout) {
        s.layout=s.publishedLayout;
        // Dancers stay lent, whatever the new rules are.
        std::erase_if(s.models,[&](Model &m) {
            hand_back(s,m);
            if (m.lent && held(s,m)) {
                s.actors.release(s.game,m.rig);
                m.rules={};
                m.tries=0;
                return false;
            }
            forget(s,m);
            return true;
        });
        s.rules=s.publishedRules;
        s.order=s.publishedOrder;
        s.displays.reset(s.scene);
        s.nextScan=0;
        s.failing=0;
    }
    s.values=s.publishedValues;
    s.applied=revision;
    const auto count=std::count_if(s.values.begin(),s.values.end(),[](const auto &v) {return v.active;});
    s.any=count!=0;
    s.liveRules.store(unsigned(count),std::memory_order_relaxed);
}
bool run(Module &s,Model &m,std::span<Object const> bones={},std::span<motion::Transform> poses={}) {
    if (!m.rules.size() || m.rules.idle(s.values) || !s.actors.exists(s.game,m.rig)) return false;
    try {m.rules.run(s.values,s.ops,bones,poses);}
    catch (...) {
        // A part with such a bone may have been replaced. Look again.
        s.actors.release(s.game,m.rig);
        m.rules={};
        m.tries=0;
        throw;
    }
    return true;
}
// A managed exception must not unwind into the game's caller.
template<class F> void guarded(Module &s,F work) {
    try {
        work();
        s.failing=0;
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        if (++s.failing<failureLimit) return;
        s.broken=true;
        s.notes.add("Bone rules stopped after repeated failures");
    }
}
bool ready(Module &s) {return s.link.ready() && s.link.on_main() && !s.broken.load(std::memory_order_relaxed);}

void tick(void *,float) {
    auto &s=mod();
    if (!s.link.on_main() || s.broken.load(std::memory_order_relaxed)) return;
    const auto revision=s.revision.load(std::memory_order_acquire);
    // No rule runs and no bone is turned: a few comparisons per frame.
    if (revision==s.applied && !s.any && s.models.empty()) return;
    guarded(s,[&] {
        if (revision!=s.applied) take(s,revision);
        if (const auto now=GetTickCount64();s.any && now>=s.nextScan) {
            s.nextScan=now+scanInterval;
            scan(s);
        }
        for (auto &m:s.models) if (!m.lent) run(s,m);
        if (!s.any && std::none_of(s.models.begin(),s.models.end(),[](const Model &m) {return m.lent;})) {
            for (auto &m:s.models) forget(s,m);
            s.models.clear();
            s.nextScan=0;
        }
    });
}
// The model of a dancer, whose bones its own module poses from now on.
Model *borrow(Module &s,Object animator) {
    auto *m=find(s,animator);
    if (!m && !s.rules.empty()) m=see(s,animator,false);
    if (!m || m->lent) return m;
    hand_back(s,*m);
    m->lent=true;
    return m;
}
void display_awake(Object self) {
    auto &s=mod();
    // Without rules nothing is kept. The next ones start with a search.
    if (!self || s.rules.empty() || !s.link.on_main()) return;
    try {s.displays.awake(s.scene,self);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}

void connect(Module &s) {
    s.ops.read=[&s](void *bone) {return s.actors.local(bone);};
    s.ops.write=[&s](void *bone,const motion::Transform &pose) {
        s.actors.place(bone,pose);
        s.writes.fetch_add(1,std::memory_order_relaxed);
    };
}
bool discover(Binder &b) {
    auto &s=mod();
    s.game.bind(b);
    s.actors.bind(b);
    s.scene.bind(b);
    Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (!b.missing->empty()) return false;
    connect(s);
    // Menus are a part of their own: without them the squad still works.
    std::string lacking;
    {
        const auto needed=std::exchange(b.missing,&lacking);
        s.menus=s.displays.bind(b,models::BoneRules,&display_awake);
        b.missing=needed;
    }
    if (!s.menus) s.notes.add("Bone rules without menu characters: "+lacking);
    lacking.clear();
    Call<void(Object)> update;
    {
        const auto needed=std::exchange(b.missing,&lacking);
        b.call(update,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
        b.missing=needed;
    }
    if (!world::attach(reinterpret_cast<void *>(late.fn),world::Rules,&tick)) {
        b.lack("TailLateTick hook");
        return false;
    }
    s.pausedFrames=world::attach_paused(reinterpret_cast<void *>(update.fn),world::Rules);
    return true;
}
}

void configure(const Scripts &scripts,std::ostream &log) {
    const auto &state=scripts.engine();
    if (state.boneRules.empty() && !used.load(std::memory_order_relaxed)) return;
    used=true;
    auto &s=mod();
    s.ruleCount=state.boneRules.size();
    s.notes.clear();
    s.dirty=true;
    s.broken=false;
    std::vector<std::array<std::string,2>> bones;
    for (const auto &r:state.boneRules) {
        // Bones of other models are other bones.
        const auto model=motion::plain(r.model)+'/';
        bones.push_back({model+motion::plain(r.rule.source),model+motion::plain(r.rule.target)});
    }
    auto order=motion::order_rules(bones);
    s.looped=order.looped.size();
    log<<"Bone rules declared="<<s.ruleCount<<" looped="<<s.looped<<'\n';
    for (const auto i:order.looped) {
        const auto &r=state.boneRules[i];
        log<<"Bone rule left out: "<<r.source<<" ["<<r.section<<"]: "<<r.rule.target<<" depends on itself\n";
    }
    {
        std::lock_guard lock(s.guard);
        s.publishedOrder=std::move(order.order);
    }
    s.link.request(s.ruleCount!=0);
    // The first frame of the new scripts carries their values.
    if (!s.ruleCount) publish(scripts,false);
}
void publish(const Scripts &scripts,bool hidden) {
    if (!used.load(std::memory_order_relaxed)) return;
    auto &s=mod();
    const auto &state=scripts.engine();
    if (!s.dirty && (!s.ruleCount || (state.boneRuleRevision==s.seen && hidden==s.hidden))) return;
    {
        std::lock_guard lock(s.guard);
        if (s.dirty) {
            s.publishedRules=state.boneRules;
            ++s.publishedLayout;
        }
        s.publishedValues.clear();
        for (const auto &v:state.boneRuleValues) s.publishedValues.push_back({v.strength,v.active && !hidden});
        if (s.dirty) {
            // A rule that cannot run does not keep the module busy either.
            std::vector<char> runs(s.publishedValues.size());
            for (const auto i:s.publishedOrder) runs[i]=1;
            s.runs=std::move(runs);
        }
        for (size_t i=0;i<s.publishedValues.size();++i) if (!s.runs[i]) s.publishedValues[i].active=false;
    }
    s.dirty=false;
    s.hidden=hidden;
    s.seen=state.boneRuleRevision;
    s.revision.fetch_add(1,std::memory_order_release);
}
void on_frame() {
    if (!used.load(std::memory_order_relaxed)) return;
    auto &s=mod();
    s.link.on_frame(s.game.api,s.game.fields,&discover);
}
void report(std::ostream &log) {
    if (!used.load(std::memory_order_relaxed)) return;
    auto &s=mod();
    s.notes.write(log);
    const Module::Snapshot now{s.link.state.load(),s.ruleCount,s.liveRules.load(),s.modelCount.load(),s.bound.load(),s.failures.load()};
    if (now==s.reported) return;
    s.reported=now;
    log<<"Bone rules "<<engine::label(now.state)<<" rules="<<now.rules<<" looped="<<s.looped<<" active="<<now.live
       <<" models="<<now.models<<" bound="<<now.bound<<" writes="<<s.writes.load()<<" failures="<<now.failures;
    if (s.link.ready()) log<<" menus="<<s.menus<<" pausedFrames="<<s.pausedFrames;
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    log<<std::endl;
}

void lend(Object animator) {
    if (!used.load(std::memory_order_relaxed)) return;
    auto &s=mod();
    if (!ready(s)) return;
    guarded(s,[&] {borrow(s,animator);});
}
void take_back(Object animator) {
    if (!used.load(std::memory_order_relaxed)) return;
    auto &s=mod();
    if (!ready(s)) return;
    guarded(s,[&] {
        auto *m=find(s,animator);
        if (!m) return;
        hand_back(s,*m);
        m->lent=false;
    });
}
bool pose(Object animator,std::span<Object const> bones,std::span<motion::Transform> poses) {
    if (!used.load(std::memory_order_relaxed)) return false;
    auto &s=mod();
    if (!ready(s) || (!s.any && s.models.empty())) return false;
    bool ran{};
    guarded(s,[&] {
        // Rules can come while the dance goes on.
        auto *m=borrow(s,animator);
        if (!m) return;
        if (m->tries<attempts && s.any) bind(s,*m);
        ran=run(s,*m,bones,poses);
    });
    return ran;
}
bool turns(Object animator) {
    if (!used.load(std::memory_order_relaxed)) return false;
    auto &s=mod();
    if (!ready(s) || !s.any) return false;
    const auto *m=find(s,animator);
    return m && m->rules.size() && !m->rules.idle(s.values);
}
}
