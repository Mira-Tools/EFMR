#include "layers.h"
#include "game/engine_link.h"
#include "game/world_tick.h"
#include <algorithm>
#include <ostream>

namespace ef::layers {
namespace {
using namespace il2cpp;
using engine::Call;
constexpr int32_t maxCanvases=256,maxGroups=64;
constexpr size_t maxLayers=1024;
constexpr unsigned failureLimit=30;
constexpr int32_t worldSpace=2; // RenderMode
// Invisible, but not the zero that the game itself may write.
constexpr float gone=1e-6f;

struct Known {
    uint32_t id{};
    Weak object{};
    Object seen{};
};
struct Held {
    uint32_t id{};
    Weak group{};
    // The component is the runtime's own, or the game's with this opacity.
    bool added{};
    float opacity=1;
};
struct Command {uint32_t id{};bool hide{};}; // id zero: show all

struct Module {
    engine::Live game;
    engine::Link link;
    engine::Notes notes;
    Call<void(Object,float)> tick;
    Call<void(Object)> update;
    Call<Object(Object,int32_t)> findAll;
    Call<int32_t(Object)> length;
    Call<Object(Object,int32_t)> valueAt;
    Call<bool(Object)> isRoot,activeSelf;
    Call<int32_t(Object)> order,mode;
    Call<Object(Object)> name,gameObject,transform,parent;
    Call<int32_t(Object)> childCount;
    Call<Object(Object,int32_t)> child;
    Call<Object(Object,Object)> component,addComponent;
    Call<float(Object)> opacity;
    Call<void(Object,float)> setOpacity;
    Call<void(Object)> destroy;
    Object (*classType)(Object){};
    Object (*typeObject)(Object){};
    Object canvasClass{},groupClass{};
    std::atomic<bool> broken{};
    // Set while the main thread has something to do.
    std::atomic<bool> busy{};
    std::mutex guard;
    std::vector<Command> commands;
    uint32_t asked{},done{};
    Listing latest;
    // Main thread only.
    std::vector<Known> known;
    std::vector<Held> held;
    uint32_t lastId{};
    unsigned failing{};
    // Report.
    std::atomic<unsigned> hiddenCount{},failures{};
    struct Snapshot {
        int state{};
        unsigned hidden{},failures{};
        uint32_t lists{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *s=new Module;return *s;}

Object target(const Module &s,Weak handle) {
    const auto o=handle?s.game.api.gchandle_get_target(handle):nullptr;
    return s.game.alive(o)?o:nullptr;
}
void drop(Module &s,Weak &handle) {
    if (handle) s.game.api.gchandle_free(handle);
    handle=0;
}
Object type_of(const Module &s,Object klass) {return s.typeObject(s.classType(klass));}

std::string name_of(const Module &s,Object o) {
    const auto text=s.name(o);
    const auto n=text?s.game.api.string_length(text):0;
    if (n<=0) return {};
    const auto chars=reinterpret_cast<const wchar_t *>(s.game.api.string_chars(text));
    std::string out(size_t(WideCharToMultiByte(CP_UTF8,0,chars,n,nullptr,0,nullptr,nullptr)),'\0');
    WideCharToMultiByte(CP_UTF8,0,chars,n,out.data(),int(out.size()),nullptr,nullptr);
    return out;
}

uint32_t identify(Module &s,Object object) {
    for (const auto &k:s.known) if (k.seen==object && target(s,k.object)==object) return k.id;
    auto &k=s.known.emplace_back();
    k.id=++s.lastId;
    k.object=s.game.api.gchandle_new_weakref(object,false);
    k.seen=object;
    return k.id;
}

Listing list(Module &s) {
    Listing out;
    out.state=Listing::Ready;
    std::erase_if(s.known,[&](Known &k) {
        if (target(s,k.object)) return false;
        drop(s,k.object);
        return true;
    });
    struct Canvas {Object object,transform;Layer layer;Object root{};};
    std::vector<Canvas> roots,nested;
    const auto all=s.findAll(type_of(s,s.canvasClass),0);
    const auto found=all?s.length(all):0;
    out.complete=found<=maxCanvases;
    for (int32_t i=0;i<std::min(found,maxCanvases);++i) {
        const auto canvas=s.valueAt(all,i);
        const auto object=s.game.alive(canvas)?s.gameObject(canvas):nullptr;
        if (!object) continue;
        Canvas c{object,s.transform(canvas),{}};
        c.layer.id=identify(s,object);
        c.layer.name=name_of(s,object);
        c.layer.order=s.order(canvas);
        c.layer.canvas=true;
        c.layer.world=s.mode(canvas)==worldSpace;
        (s.isRoot(canvas)?roots:nested).push_back(std::move(c));
    }
    for (auto &c:nested) {
        auto node=s.parent(c.transform);
        for (int depth=0;node && !c.root && depth<64;++depth,node=s.parent(node))
            if (std::any_of(roots.begin(),roots.end(),[&](const Canvas &r) {return r.transform==node;})) c.root=node;
    }
    // What is in front comes first. The game keeps the order of its groups.
    std::stable_sort(roots.begin(),roots.end(),[](const auto &a,const auto &b) {
        return a.layer.order!=b.layer.order?a.layer.order>b.layer.order:a.layer.name<b.layer.name;
    });
    auto add=[&](Layer layer) {
        if (out.layers.size()==maxLayers) {out.complete=false;return;}
        layer.hidden=std::any_of(s.held.begin(),s.held.end(),[&](const Held &h) {return h.id==layer.id;});
        out.layers.push_back(std::move(layer));
    };
    for (const auto &root:roots) {
        add(root.layer);
        const auto groups=s.childCount(root.transform);
        if (groups>maxGroups) out.complete=false;
        for (int32_t i=0;i<std::min(groups,maxGroups);++i) {
            const auto node=s.child(root.transform,i);
            const auto object=node?s.gameObject(node):nullptr;
            if (!object || !s.activeSelf(object)) continue;
            Layer layer;
            const auto own=std::find_if(nested.begin(),nested.end(),[&](const Canvas &c) {return c.object==object;});
            if (own!=nested.end()) {
                layer=own->layer;
                nested.erase(own);
            } else {
                layer.id=identify(s,object);
                layer.name=name_of(s,object);
                layer.order=root.layer.order;
                layer.world=root.layer.world;
            }
            layer.parent=root.layer.id;
            add(std::move(layer));
        }
        // Canvases further down follow.
        for (auto &c:nested) if (c.root==root.transform) {
            c.layer.parent=root.layer.id;
            add(std::move(c.layer));
        }
    }
    return out;
}

void hide(Module &s,uint32_t id) {
    if (std::any_of(s.held.begin(),s.held.end(),[&](const Held &h) {return h.id==id;})) return;
    const auto known=std::find_if(s.known.begin(),s.known.end(),[&](const Known &k) {return k.id==id;});
    const auto object=known==s.known.end()?nullptr:target(s,known->object);
    if (!object) return;
    const auto type=type_of(s,s.groupClass);
    Held h{id};
    auto group=s.component(object,type);
    if (!s.game.alive(group)) {
        group=s.addComponent(object,type);
        h.added=true;
    }
    if (!s.game.alive(group)) {
        s.notes.add("Interface layer without a group: "+name_of(s,object));
        return;
    }
    if (!h.added) h.opacity=s.opacity(group);
    // Keep the handle first. Whatever is changed can then be put back.
    h.group=s.game.api.gchandle_new_weakref(group,false);
    s.held.push_back(h);
    s.setOpacity(group,gone);
}

void show(Module &s,Held &h) {
    if (const auto group=target(s,h.group)) {
        // Another value is the game's own, written since.
        if (s.opacity(group)==gone) s.setOpacity(group,h.added?1.f:h.opacity);
        if (h.added) s.destroy(group);
    }
    drop(s,h.group);
}

void run(void *,float) {
    auto &s=mod();
    if (!s.busy.load(std::memory_order_acquire) || s.broken.load(std::memory_order_relaxed) || !s.link.on_main()) return;
    try {
        std::vector<Command> commands;
        uint32_t asked{},done{};
        {
            std::lock_guard lock(s.guard);
            commands.swap(s.commands);
            asked=s.asked;
            done=s.done;
        }
        for (const auto &command:commands) {
            if (command.hide) hide(s,command.id);
            else std::erase_if(s.held,[&](Held &h) {
                if (command.id && h.id!=command.id) return false;
                show(s,h);
                return true;
            });
        }
        // The game fades its groups in and out. Its value is kept for later.
        std::erase_if(s.held,[&](Held &h) {
            const auto group=target(s,h.group);
            if (!group) {drop(s,h.group);return true;}
            if (const auto now=s.opacity(group);now!=gone) {
                h.opacity=now;
                s.setOpacity(group,gone);
            }
            return false;
        });
        s.hiddenCount.store(unsigned(s.held.size()),std::memory_order_relaxed);
        if (asked!=done) {
            auto next=list(s);
            std::lock_guard lock(s.guard);
            s.latest=std::move(next);
            s.done=asked;
        }
        s.failing=0;
        std::lock_guard lock(s.guard);
        s.busy.store(!s.held.empty() || !s.commands.empty() || s.asked!=s.done,std::memory_order_release);
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        if (++s.failing>=failureLimit) {
            s.broken=true;
            s.notes.add("Interface layers stopped after repeated failures");
        }
    }
}

bool discover(engine::Binder &b) {
    auto &s=mod();
    s.game.bind(b);
    const auto object=b.type("UnityEngine","Object"),component=b.type("UnityEngine","Component");
    const auto gameObject=b.type("UnityEngine","GameObject"),transform=b.type("UnityEngine","Transform");
    const auto array=b.type("System","Array");
    s.canvasClass=b.type("UnityEngine","Canvas");
    s.groupClass=b.type("UnityEngine","CanvasGroup");
    b.call(s.findAll,object,"FindObjectsByType",29,{{Class},{ValueType}},true);
    b.call(s.length,array,"get_Length",Int32,{});
    b.call(s.valueAt,array,"GetValue",28,{{Int32}});
    b.call(s.isRoot,s.canvasClass,"get_isRootCanvas",Boolean,{});
    b.call(s.order,s.canvasClass,"get_sortingOrder",Int32,{});
    b.call(s.mode,s.canvasClass,"get_renderMode",ValueType,{});
    b.call(s.name,object,"get_name",String,{});
    b.call(s.gameObject,component,"get_gameObject",Class,{});
    b.call(s.transform,component,"get_transform",Class,{});
    b.call(s.activeSelf,gameObject,"get_activeSelf",Boolean,{});
    b.call(s.parent,transform,"get_parent",Class,{});
    b.call(s.childCount,transform,"get_childCount",Int32,{});
    b.call(s.child,transform,"GetChild",Class,{{Int32}});
    b.call(s.component,gameObject,"GetComponent",Class,{{Class}});
    b.call(s.addComponent,gameObject,"AddComponent",Class,{{Class}});
    b.call(s.opacity,s.groupClass,"get_alpha",Float,{});
    b.call(s.setOpacity,s.groupClass,"set_alpha",Void,{{Float}});
    b.call(s.destroy,object,"Destroy",Void,{{Class}},true);
    b.exported(s.classType,"il2cpp_class_get_type");
    b.exported(s.typeObject,"il2cpp_type_get_object");
    b.call(s.tick,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (!s.link.missing.empty()) return false;
    b.want(s.update,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    if (!world::attach(reinterpret_cast<void *>(s.tick.fn),world::Layers,&run)) {
        s.link.missing="TailLateTick hook";
        return false;
    }
    // Pages that pause the world still have layers.
    if (!world::attach_paused(reinterpret_cast<void *>(s.update.fn),world::Layers))
        s.notes.add("Interface layers wait while the world is paused");
    return true;
}
}

uint32_t ask() {
    auto &s=mod();
    if (!s.link.wanted) s.link.request(true);
    if (!s.link.ready() || s.broken) return 0;
    std::lock_guard lock(s.guard);
    // Zero means that nothing was asked.
    if (!++s.asked) ++s.asked;
    s.busy.store(true,std::memory_order_release);
    return s.asked;
}

bool answered(uint32_t number) {
    auto &s=mod();
    std::lock_guard lock(s.guard);
    return int32_t(s.done-number)>=0;
}

Listing listing() {
    auto &s=mod();
    Listing out;
    const auto state=s.link.state.load();
    if (s.broken || state==engine::Link::Unavailable) out.state=Listing::Unavailable;
    else if (state==engine::Link::Ready) {
        std::lock_guard lock(s.guard);
        out=s.latest;
        out.state=Listing::Ready;
    }
    return out;
}

bool set(std::span<const uint32_t> ids,bool hidden) {
    auto &s=mod();
    std::lock_guard lock(s.guard);
    for (const auto id:ids) if (std::none_of(s.latest.layers.begin(),s.latest.layers.end(),
        [&](const Layer &l) {return l.id==id;})) return false;
    for (const auto id:ids) s.commands.push_back({id,hidden});
    if (!ids.empty()) s.busy.store(true,std::memory_order_release);
    return true;
}

void show_all() {
    auto &s=mod();
    if (!s.link.wanted) return;
    std::lock_guard lock(s.guard);
    s.commands.assign(1,{});
    s.busy.store(true,std::memory_order_release);
}

void on_frame() {
    auto &s=mod();
    if (s.link.wanted) s.link.on_frame(s.game.api,s.game.fields,&discover);
}

void report(std::ostream &log) {
    auto &s=mod();
    if (!s.link.wanted) return;
    s.notes.write(log);
    Module::Snapshot now{s.link.state.load(),s.hiddenCount.load(),s.failures.load()};
    size_t count{};
    {
        std::lock_guard lock(s.guard);
        now.lists=s.done;
        count=s.latest.layers.size();
    }
    if (now==s.reported) return;
    s.reported=now;
    log<<"Interface layers "<<engine::label(now.state)<<" listed="<<count<<" lists="<<now.lists<<" hidden="<<now.hidden
       <<" failures="<<now.failures;
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    log<<std::endl;
}
}
