#include "model_nodes.h"
#include "engine_link.h"
#include "model_events.h"
#include "node_pose.h"
#include "world_tick.h"
#include "script/scripts.h"
#include <algorithm>
#include <ostream>
#include <utility>

namespace ef::nodes {
namespace {
using namespace il2cpp;
using engine::Binder;
using engine::Call;
constexpr uint64_t scanInterval=250;
constexpr int32_t squadSlots=4;
// A model can still be assembled when it is first seen.
constexpr unsigned pathAttempts=8;
// Ticks in a row that may fail before the module gives up.
constexpr unsigned failureLimit=30;

// One rule on one model.
struct Binding {
    size_t rule{};
    // The node, or the anchor of a prop.
    Weak node{},child{};
    int32_t children=-1;
    // The active child last found not to be the wanted one.
    Object rejected{};
    bool conflicted{};
};
struct Model {
    Weak root{};
    Object seen{};
    // Of the current squad, and seen by the running scan.
    bool squad{},present{};
    unsigned attempts{};
    std::string name;
    std::vector<Binding> bindings;
};
struct Held {
    Weak node{};
    Object seen{};
    // A prop that left its anchor is posed anew by the game.
    Object parent{};
    Lease lease;
    uint64_t tick{};
};

struct Fx {
    uid::UnityApi api;
    Fields fields;
    engine::Link link;
    engine::Notes notes;
    Call<void(Object,float)> tick;
    Call<Object()> player;
    Call<bool(Object)> loading;
    Call<int32_t(Object)> count;
    Call<Object(Object,int32_t)> member;
    Call<Object(Object)> modelCom,model;
    Call<Object(Object)> name,gameObject,objectTransform,componentTransform,parent;
    Call<bool(Object)> activeSelf,activeInHierarchy;
    Call<int32_t(Object)> childCount;
    Call<Object(Object,int32_t)> child;
    Call<void(Object,Vec3 *,Quat *)> read;
    Call<void(Object,Vec3,Quat)> write;
    Call<Object(Object,int32_t)> findAll;
    Call<int32_t(Object)> length;
    Call<Object(Object,int32_t)> valueAt;
    Object (*classType)(Object){};
    Object (*typeObject)(Object){};
    Object displayClass{};
    size_t squad=SIZE_MAX,cachedPtr=SIZE_MAX;
    bool displays{},pausedFrames{};
    // Repeated failures ended the module until the next reload.
    std::atomic<bool> broken{};
    // Published by the render thread under guard.
    std::mutex guard;
    std::vector<EngineNode> publishedRules;
    std::vector<EngineNodeValue> publishedValues;
    unsigned publishedLayout{};
    std::atomic<unsigned> revision{};
    // Render thread only.
    bool dirty{},hidden{};
    uint64_t seen{};
    size_t ruleCount{};
    // Main thread only.
    unsigned applied{},layout{};
    std::vector<EngineNode> rules;
    std::vector<EngineNodeValue> values;
    bool live{},searched{};
    unsigned failing{};
    uint64_t now{},nextScan{};
    std::vector<Model> models;
    std::vector<Weak> displayed;
    std::vector<Held> held;
    // Report.
    std::atomic<unsigned> liveRules{},modelCount{},bound{},moved{};
    std::atomic<uint64_t> writes{},returns{},failures{},scans{};
    struct Snapshot {
        int state{};
        size_t rules{};
        unsigned live{},models{},bound{},moved{};
        uint64_t failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Fx &fx() {static auto *s=new Fx;return *s;}

Object target(const Fx &s,Weak handle) {
    const auto o=handle?s.api.gchandle_get_target(handle):nullptr;
    return engine::field(o,s.cachedPtr)?o:nullptr;
}
void drop(Fx &s,Weak &handle) {
    if (handle) s.api.gchandle_free(handle);
    handle=0;
}
void watch(Fx &s,Weak &handle,Object o) {
    drop(s,handle);
    handle=s.api.gchandle_new_weakref(o,false);
}

std::string name_of(const Fx &s,Object o) {
    const auto text=s.name(o);
    const auto n=text?s.api.string_length(text):0;
    if (n<=0) return {};
    const auto chars=reinterpret_cast<const wchar_t *>(s.api.string_chars(text));
    std::string out(size_t(WideCharToMultiByte(CP_UTF8,0,chars,n,nullptr,0,nullptr,nullptr)),'\0');
    WideCharToMultiByte(CP_UTF8,0,chars,n,out.data(),int(out.size()),nullptr,nullptr);
    return out;
}
// Instantiated prefabs carry the suffix, once per copy.
std::string prefab(std::string name) {
    constexpr std::string_view suffix="(Clone)";
    while (name.ends_with(suffix)) {
        name.resize(name.size()-suffix.size());
        while (name.ends_with(' ')) name.pop_back();
    }
    return name;
}
bool same_name(std::string_view a,std::string_view b) {
    auto fold=[](char c){return c>='A' && c<='Z'?char(c+32):c;};
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[&](char x,char y){return fold(x)==fold(y);});
}

void release_model(Fx &s,Model &m) {
    for (auto &b:m.bindings) {drop(s,b.node);drop(s,b.child);}
    drop(s,m.root);
    m.bindings.clear();
}

enum class Path { Found, Missing, Ambiguous };
// Transform.Find would hide a second node of the same name.
Path walk(const Fx &s,Object node,std::string_view path,Object &out) {
    for (;;) {
        const auto end=path.find('/');
        const auto part=path.substr(0,end);
        Object next{};
        const auto n=std::min(s.childCount(node),4096);
        for (int32_t i=0;i<n;++i) {
            const auto c=s.child(node,i);
            if (!c || name_of(s,c)!=part) continue;
            if (next) return Path::Ambiguous;
            next=c;
        }
        if (!next) return Path::Missing;
        if (end==path.npos) {out=next;return Path::Found;}
        node=next;
        path.remove_prefix(end+1);
    }
}

// The prefab can be the model object itself or sit right below it.
Object prefab_root(const Fx &s,Object root,const std::string &rootName,const std::string &model) {
    if (same_name(rootName,model)) return root;
    const auto n=std::min(s.childCount(root),64);
    for (int32_t i=0;i<n;++i)
        if (const auto c=s.child(root,i);c && same_name(prefab(name_of(s,c)),model)) return c;
    return nullptr;
}

void bind(Fx &s,Model &m,Object root) {
    const bool last=++m.attempts==pathAttempts;
    std::string named;
    unsigned matched=0;
    for (size_t i=0;i<s.rules.size();++i) {
        const auto &rule=s.rules[i];
        const auto base=prefab_root(s,root,m.name,rule.model);
        if (!base) continue;
        ++matched;
        if (std::any_of(m.bindings.begin(),m.bindings.end(),[&](const auto &b){return b.rule==i;})) continue;
        Object node{};
        const auto path=walk(s,base,rule.path,node);
        if (path==Path::Found) watch(s,m.bindings.emplace_back(Binding{i}).node,node);
        else if (path==Path::Ambiguous || last)
            s.notes.add("Engine nodes "+rule.source+" ["+rule.section+"]: "+
                        (path==Path::Ambiguous?"more than one ":"no ")+rule.path+" in "+m.name);
    }
    // Names of models, so that an author can see what to write.
    if (m.attempts==1) s.notes.add("Engine nodes model "+m.name+" rules="+std::to_string(matched));
    if (matched && matched==m.bindings.size()) m.attempts=pathAttempts;
}

void see(Fx &s,Object root,bool squad) {
    if (!engine::field(root,s.cachedPtr)) return;
    for (auto &m:s.models) if (m.seen==root && target(s,m.root)==root) {
        m.squad=squad;
        m.present=true;
        return;
    }
    auto &m=s.models.emplace_back();
    watch(s,m.root,root);
    m.seen=root;
    m.squad=squad;
    m.present=true;
    m.name=prefab(name_of(s,root));
}

void scan(Fx &s) {
    ++s.scans;
    if (!s.searched && s.displays) {
        // Displays that were there before the hook. Order does not matter.
        s.searched=true;
        const auto all=s.findAll(s.typeObject(s.classType(s.displayClass)),0);
        const auto n=all?std::min(s.length(all),256):0;
        for (int32_t i=0;i<n;++i)
            if (const auto o=s.valueAt(all,i);o && std::none_of(s.displayed.begin(),s.displayed.end(),
                [&](Weak w){return s.api.gchandle_get_target(w)==o;}))
                watch(s,s.displayed.emplace_back(),o);
    }
    const auto squad=engine::field(s.player(),s.squad);
    // While a squad loads, its members keep what they have.
    const bool loading=squad && s.loading(squad);
    if (squad && !loading) {
        const auto n=std::min(s.count(squad),squadSlots);
        for (int32_t i=0;i<n;++i) {
            const auto entity=s.member(squad,i);
            const auto com=entity?s.modelCom(entity):nullptr;
            const auto go=com?s.model(com):nullptr;
            if (engine::field(go,s.cachedPtr)) see(s,s.objectTransform(go),true);
        }
    }
    std::erase_if(s.displayed,[&](Weak &w) {
        const auto display=target(s,w);
        if (!display) {drop(s,w);return true;}
        if (s.activeInHierarchy(s.gameObject(display))) see(s,s.componentTransform(display),false);
        return false;
    });
    unsigned bound=0;
    std::erase_if(s.models,[&](Model &m) {
        const bool present=std::exchange(m.present,false);
        const auto root=target(s,m.root);
        if (!root || !(present || (loading && m.squad))) {release_model(s,m);return true;}
        if (m.attempts<pathAttempts) bind(s,m,root);
        bound+=unsigned(m.bindings.size());
        return false;
    });
    s.modelCount.store(unsigned(s.models.size()),std::memory_order_relaxed);
    s.bound.store(bound,std::memory_order_relaxed);
}

// The prop on an anchor: its only active child, of the given name if the
// rule has one. The names are read again only when the children change.
Object prop(Fx &s,Binding &b,const EngineNode &rule,Object anchor) {
    const auto n=std::min(s.childCount(anchor),64);
    if (const auto known=target(s,b.child);known && n==b.children && s.parent(known)==anchor &&
        s.activeSelf(s.gameObject(known))) return known;
    if (n!=b.children) b.rejected=nullptr;
    b.children=n;
    Object found{},other{};
    for (int32_t i=0;i<n;++i) {
        const auto c=s.child(anchor,i);
        if (!c || !s.activeSelf(s.gameObject(c))) continue;
        if (!rule.child.empty() && (c==b.rejected || !same_name(prefab(name_of(s,c)),rule.child))) {other=c;continue;}
        // Which of two is the prop is not for the runtime to guess.
        if (found) {drop(s,b.child);return nullptr;}
        found=c;
    }
    b.rejected=other;
    if (found) watch(s,b.child,found);
    else drop(s,b.child);
    return found;
}

void put(Fx &s,Held &h,Object node,const LocalPose &pose) {
    s.write(node,pose.position,pose.rotation);
    LocalPose back;
    s.read(node,&back.position,&back.rotation);
    h.lease.wrote(back);
}

void move(Fx &s,Binding &b,const EngineNode &rule,const EngineNodeValue &value) {
    const auto anchor=target(s,b.node);
    const auto node=anchor && rule.prop?prop(s,b,rule,anchor):anchor;
    if (!node) return;
    auto h=std::find_if(s.held.begin(),s.held.end(),[&](const Held &h){return h.seen==node && target(s,h.node)==node;});
    if (h!=s.held.end() && h->tick==s.now) {
        // The first rule in load order keeps the node.
        if (!b.conflicted) s.notes.add("Engine nodes "+rule.source+" ["+rule.section+"]: "+rule.path+" already moved by another rule");
        b.conflicted=true;
        return;
    }
    if (h==s.held.end()) {
        h=s.held.emplace(s.held.end());
        watch(s,h->node,node);
        h->seen=node;
    }
    h->tick=s.now;
    const auto parent=rule.prop?anchor:nullptr;
    if (h->parent!=parent) {h->parent=parent;h->lease={};}
    LocalPose now;
    s.read(node,&now.position,&now.rotation);
    const Shift shift{{value.offset[0],value.offset[1],value.offset[2]},
                      {value.rotation[0],value.rotation[1],value.rotation[2],value.rotation[3]}};
    if (const auto pose=h->lease.apply(now,shift)) {
        put(s,*h,node,*pose);
        s.writes.fetch_add(1,std::memory_order_relaxed);
    }
}

// Nodes that no rule moved in this tick go back to the game.
void hand_back(Fx &s) {
    std::erase_if(s.held,[&](Held &h) {
        if (h.tick==s.now) return false;
        const auto node=target(s,h.node);
        if (node && (!h.parent || s.parent(node)==h.parent)) {
            LocalPose now;
            s.read(node,&now.position,&now.rotation);
            if (const auto pose=h.lease.release(now)) {
                s.write(node,pose->position,pose->rotation);
                s.returns.fetch_add(1,std::memory_order_relaxed);
            }
        }
        drop(s,h.node);
        return true;
    });
}

void take(Fx &s,unsigned revision) {
    std::lock_guard lock(s.guard);
    if (s.layout!=s.publishedLayout) {
        // Models resolve against the new rules at once. Nodes that stay
        // under a rule keep the original they already know.
        s.layout=s.publishedLayout;
        s.rules=s.publishedRules;
        for (auto &m:s.models) release_model(s,m);
        s.models.clear();
        s.nextScan=0;
        s.searched=false;
        s.failing=0;
    }
    s.values=s.publishedValues;
    s.applied=revision;
    const auto live=std::count_if(s.values.begin(),s.values.end(),[](const auto &v){return v.active;});
    s.live=live;
    s.liveRules.store(unsigned(live),std::memory_order_relaxed);
}

void tick(void *,float) {
    auto &s=fx();
    if (!s.link.on_main() || s.broken.load(std::memory_order_relaxed)) return;
    const auto revision=s.revision.load(std::memory_order_acquire);
    // Nothing to move and nothing moved: a few comparisons per frame.
    if (revision==s.applied && !s.live && s.held.empty()) return;
    try {
        if (revision!=s.applied) take(s,revision);
        ++s.now;
        if (s.live) {
            if (const auto now=GetTickCount64();now>=s.nextScan) {
                s.nextScan=now+scanInterval;
                scan(s);
            }
            for (auto &m:s.models) for (auto &b:m.bindings)
                if (s.values[b.rule].active) move(s,b,s.rules[b.rule],s.values[b.rule]);
        }
        hand_back(s);
        s.moved.store(unsigned(s.held.size()),std::memory_order_relaxed);
        s.failing=0;
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        if (++s.failing<failureLimit) return;
        s.broken=true;
        s.notes.add("Engine nodes stopped after repeated failures");
    }
}

void display_awake(Object self) {
    auto &s=fx();
    // Without rules nothing is kept. The next ones start with a search.
    if (!self || s.rules.empty() || !s.link.on_main()) return;
    try {
        if (s.displayed.size()>=64) std::erase_if(s.displayed,[&](Weak &w) {
            if (target(s,w)) return false;
            drop(s,w);
            return true;
        });
        watch(s,s.displayed.emplace_back(),self);
    } catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}

bool discover(Binder &b) {
    auto &s=fx();
    const auto object=b.type("UnityEngine","Object"),component=b.type("UnityEngine","Component");
    const auto gameObject=b.type("UnityEngine","GameObject"),transform=b.type("UnityEngine","Transform");
    const auto array=b.type("System","Array");
    const auto squad=b.type("Beyond.Gameplay.Core","SquadManager");
    b.call(s.player,b.type("Beyond.Gameplay","GameInstance"),"get_player",Class,{},true);
    b.call(s.loading,squad,"get_isSquadLoading",Boolean,{});
    b.call(s.count,squad,"get_slotCount",Int32,{});
    b.call(s.member,squad,"GetMemberBySlot",Class,{integer});
    b.call(s.modelCom,b.type("Beyond.Gameplay.Core","Entity"),"get_modelCom",Class,{});
    b.call(s.model,b.type("Beyond.Gameplay.View","BaseModelComponent"),"get_model",Class,{});
    b.call(s.name,object,"get_name",String,{});
    b.call(s.gameObject,component,"get_gameObject",Class,{});
    b.call(s.componentTransform,component,"get_transform",Class,{});
    b.call(s.objectTransform,gameObject,"get_transform",Class,{});
    b.call(s.activeSelf,gameObject,"get_activeSelf",Boolean,{});
    b.call(s.activeInHierarchy,gameObject,"get_activeInHierarchy",Boolean,{});
    b.call(s.parent,transform,"get_parent",Class,{});
    b.call(s.childCount,transform,"get_childCount",Int32,{});
    b.call(s.child,transform,"GetChild",Class,{{Int32}});
    b.call(s.read,transform,"GetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(s.write,transform,"SetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    s.squad=b.offset(b.type("Beyond.Gameplay","GamePlayer"),"squadManager");
    s.cachedPtr=b.offset(object,"m_CachedPtr");
    const auto manager=b.type("Beyond.Gameplay.View","CameraManager");
    b.call(s.tick,manager,"TailLateTick",Void,{{Float}});
    if (!s.link.missing.empty()) return false;
    // Menus are a part of their own: without them the squad still works.
    std::string lacking;
    b.missing=&lacking;
    s.displayClass=b.type("Beyond.Gameplay.View","CharUIModelMono");
    Call<void(Object)> awake,update;
    b.call(awake,s.displayClass,"OnAwake",Void,{});
    b.call(update,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    b.call(s.length,array,"get_Length",Int32,{});
    b.call(s.valueAt,array,"GetValue",28,{{Int32}});
    b.call(s.findAll,object,"FindObjectsByType",29,{{Class},{ValueType}},true);
    b.exported(s.classType,"il2cpp_class_get_type");
    b.exported(s.typeObject,"il2cpp_type_get_object");
    s.displays=lacking.empty();
    if (s.displays && !models::attach(reinterpret_cast<void *>(awake.fn),models::UiAwake,models::After,models::Nodes,&display_awake)) {
        s.displays=false;
        lacking="CharUIModelMono.OnAwake hook";
    }
    if (!s.displays) s.notes.add("Engine nodes without menu characters: "+lacking);
    if (!world::attach(reinterpret_cast<void *>(s.tick.fn),world::Nodes,&tick)) {
        s.link.missing="TailLateTick hook";
        return false;
    }
    s.pausedFrames=world::attach_paused(reinterpret_cast<void *>(update.fn),world::Nodes);
    return true;
}
}

void configure(const Scripts &scripts,std::ostream &log) {
    auto &s=fx();
    const auto &state=scripts.engine();
    const auto before=s.ruleCount;
    s.ruleCount=state.nodes.size();
    if (!before && !s.ruleCount) return;
    log<<"Engine nodes rules="<<s.ruleCount<<'\n';
    s.notes.clear();
    s.dirty=true;
    s.broken=false;
    s.link.request(s.ruleCount!=0);
    // The first frame of the new scripts carries their values.
    if (!s.ruleCount) publish(scripts,false);
}

void publish(const Scripts &scripts,bool hidden) {
    auto &s=fx();
    if (!s.dirty && !s.ruleCount) return;
    const auto &state=scripts.engine();
    if (!s.dirty && state.nodeRevision==s.seen && hidden==s.hidden) return;
    {
        std::lock_guard lock(s.guard);
        if (s.dirty) {
            s.publishedRules=state.nodes;
            ++s.publishedLayout;
        }
        s.publishedValues=state.nodeValues;
        if (hidden) for (auto &v:s.publishedValues) v.active=false;
    }
    s.dirty=false;
    s.hidden=hidden;
    s.seen=state.nodeRevision;
    s.revision.fetch_add(1,std::memory_order_release);
}

void on_frame() {
    auto &s=fx();
    s.link.on_frame(s.api,s.fields,&discover);
}

void report(std::ostream &log) {
    auto &s=fx();
    s.notes.write(log);
    const Fx::Snapshot now{s.link.state.load(),s.ruleCount,s.liveRules.load(),s.modelCount.load(),
        s.bound.load(),s.moved.load(),s.failures.load()};
    if (now==s.reported) return;
    s.reported=now;
    log<<"Engine nodes "<<engine::label(now.state)<<" rules="<<now.rules<<" active="<<now.live<<" models="<<now.models
       <<" bound="<<now.bound<<" moved="<<now.moved<<" writes="<<s.writes.load()<<" returns="<<s.returns.load()
       <<" scans="<<s.scans.load()<<" failures="<<now.failures;
    if (s.link.ready()) log<<" menus="<<s.displays<<" pausedFrames="<<s.pausedFrames;
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    log<<std::endl;
}
}
