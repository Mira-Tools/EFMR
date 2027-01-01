#include "dash_companions.h"
#include "efmi/resources.h"
#include "script/syntax.h"
#include <algorithm>
#include <cstring>
#include <utility>

namespace ef::dash {
using namespace il2cpp;
using engine::field;
namespace {
constexpr uint8_t mainCategory=0; // Beyond.Resource.RootCategory.Main
// Renderers of the last picture may still use the meshes of a copy.
constexpr int lingerFrames=5;
// A successor starts while the effect before it still shows, but not in
// every frame for one that ends at once.
constexpr float overlap=.4f;
constexpr double rest=.5;
constexpr size_t maxNodes=1024;
constexpr int maxDepth=24;

template<class T> T value(Object o,size_t offset) {
    T v{};
    if (o && offset!=SIZE_MAX) std::memcpy(&v,static_cast<char *>(o)+offset,sizeof v);
    return v;
}
bool flag(Object o,size_t offset) {return value<uint8_t>(o,offset)!=0;}

// The entries of a Dictionary with int keys. A free one has the hash -1.
template<class V> struct Entry {int32_t hash,next,key,unused;V value;};
template<class V> std::vector<std::pair<int,V>> entries(const engine::Live &live,Object dictionary) {
    std::vector<std::pair<int,V>> out;
    if (!dictionary) return out;
    const auto klass=live.object_class(dictionary);
    const auto list=live.fields.class_get_field_from_name(klass,"_entries"),count=live.fields.class_get_field_from_name(klass,"_count");
    if (!list || !count) return out;
    const auto array=field(dictionary,live.fields.field_get_offset(list));
    const auto n=std::min(size_t(std::max(value<int32_t>(dictionary,live.fields.field_get_offset(count)),0)),engine::length(array));
    const auto *e=engine::elements<Entry<V>>(array);
    for (size_t i=0;i<n && i<256;++i) if (e[i].hash>=0 && e[i].hash==(e[i].key&0x7fffffff)) out.emplace_back(e[i].key,e[i].value);
    return out;
}
std::string short_name(std::string name) {
    for (const std::string_view end:{"ActionData","ActData"}) if (name.ends_with(end)) return name.substr(0,name.size()-end.size());
    return name;
}
}

void Companions::bind(engine::Binder &b) {
    missing.clear();
    const auto needed=std::exchange(b.missing,&missing);
    auto &c=calls;
    constexpr const char *space="Beyond.Gameplay.Core.CharInteractPerform";
    const auto handle=b.type(space,"CharPerformHandleBase"),description=b.type(space,"CharInteractPerformRuntimeCfg");
    const auto prop=b.type(space,"TmpObjectInst"),cast=b.type(space,"CharInteractPerformActor"),step=b.type(space,"CharInteractPerformActionData");
    const auto actor=b.type(space,"ActorActData");
    c.effectStep=b.type(space,"EffectPlayActData");
    c.propStep=b.type(space,"ObjectShowActData");
    c.motionStep=b.type(space,"ObjectAnimActData");
    c.partStep=b.type(space,"CharMeshGroupShowActData");
    b.call(c.description,handle,"get_interactPerformCfg",Class,{});
    b.call(c.visible,prop,"get_finalActive",Boolean,{});
    at.props=b.offset(handle,"m_tmpObjects");
    at.effects=b.offset(handle,"m_effects");
    for (size_t i=0;i<4;++i) {
        constexpr const char *names[]={"preStartActions","startActions","loopActions","endActions"};
        at.steps[i]=b.offset(description,names[i]);
    }
    at.cast=b.offset(description,"tmpObjects");
    at.file=b.offset(cast,"tmpObjectPathHash");
    at.devOnly=b.offset(step,"devOnly");
    at.event=b.offset(step,"useEvent");
    at.delay=b.offset(step,"delay");
    at.actor=b.offset(actor,"actorIndex");
    at.effectShown=b.offset(c.effectStep,"show");
    at.material=b.offset(c.effectStep,"isVFX");
    at.holder=b.offset(c.effectStep,"attachedActorType");
    at.propShown=b.offset(c.propStep,"show");
    at.part=b.offset(c.partStep,"meshGroup");
    at.partShown=b.offset(c.partStep,"show");
    at.allParts=b.offset(c.partStep,"applyToAll");
    at.object=b.offset(prop,"go");

    const auto loader=b.type("Beyond.Resource","I18NAssetLoader"),file=b.type("Beyond.Resource","FAssetProxyHandle");
    const auto object=b.type("UnityEngine","Object"),objects=b.type("UnityEngine","GameObject"),component=b.type("UnityEngine","Component");
    const auto transforms=b.type("UnityEngine","Transform"),behaviour=b.type("UnityEngine","Behaviour");
    const auto collider=b.type("UnityEngine","Collider"),particles=b.type("UnityEngine","ParticleSystem");
    b.call(c.load,loader,"LoadAsync",ValueType,{{ValueType},{Class},integer},true);
    b.call(c.done,file,"get_isDone",Boolean,{});
    b.call(c.failed,file,"get_hasError",Boolean,{});
    b.call(c.dispose,file,"Dispose",Void,{});
    b.call(c.copy,object,"Instantiate",Class,{{Class},{Class},{Boolean}},true);
    b.call(c.destroy,object,"Destroy",Void,{{Class}},true);
    b.call(c.setActive,objects,"SetActive",Void,{{Boolean}});
    b.call(c.componentsIn,objects,"GetComponentsInChildren",29,{{Class},{Boolean}});
    b.call(c.transform,objects,"get_transform",Class,{});
    b.call(c.gameObject,component,"get_gameObject",Class,{});
    b.call(c.parent,transforms,"get_parent",Class,{});
    b.call(c.name,object,"get_name",String,{});
    b.call(c.childCount,transforms,"get_childCount",Int32,{});
    b.call(c.child,transforms,"GetChild",Class,{integer});
    b.call(c.getLocal,transforms,"GetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(c.setLocal,transforms,"SetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(c.enable,behaviour,"set_enabled",Void,{{Boolean}});
    b.call(c.enableCollider,collider,"set_enabled",Void,{{Boolean}});
    b.call(c.emits,particles,"IsAlive",Boolean,{{Boolean}});
    c.prefabType=b.type_object(objects);
    c.animatorType=b.type_object(b.type("UnityEngine","Animator"));
    c.colliderType=b.type_object(collider);
    c.particleType=b.type_object(particles);

    const auto manager=b.type("Beyond.Gameplay","EffectManager"),instance=b.type("Beyond.Gameplay","EffectInstance");
    c.effects=b.statics(b.type("Beyond.Gameplay","GameInstance"),"effectManager");
    b.call(c.effect,manager,"CreateEffectOnTransformWithOffset",GenericInst,
        {{String},{Class},{Boolean},{ValueType},{Class},{Class}});
    b.call(c.uid,instance,"get_instanceUid",9,{});
    b.call(c.pooled,instance,"get_inPool",Boolean,{});
    b.call(c.valid,instance,"get_isValid",Boolean,{});
    b.call(c.recycled,instance,"get_recycled",Boolean,{});
    b.call(c.loading,instance,"get_loadState",ValueType,{});
    b.call(c.finish,instance,"Finish",Void,{{Boolean},{Boolean}});
    at.name=b.offset(instance,"m_effectName");
    at.body=b.offset(instance,"m_effectObj");
    at.target=b.offset(instance,"m_followTarget");
    at.offset=b.offset(instance,"m_followLocalOffset");
    at.turns=b.offset(instance,"m_followRot");
    at.scale=b.offset(instance,"m_followScaleTrans");
    at.left=b.offset(instance,"m_remainTime");
    at.loops=b.offset(instance,"m_isLoop");
    b.call(c.setPart,b.type("Beyond.Gameplay.Core","AbilitySystemUtils"),"SetModelPartRenderer",Int32,
        {{Class},{ValueType},{Boolean},{Int32}},true);
    b.call(c.releasePart,b.type("Beyond.Gameplay.View","BaseModelComponent"),"ReleaseRendererEnableHandle",Void,{{Int32}});
    b.missing=needed;

    const engine::Binder::Part part(b);
    b.exported(c.className,"il2cpp_class_get_name");
    const auto body=b.type("UnityEngine","Rigidbody");
    b.call(c.setKinematic,body,"set_isKinematic",Void,{{Boolean}});
    c.bodyType=b.type_object(body);
    // Steps that leave nothing behind which the picture would miss.
    c.harmless.clear();
    for (const auto name:{"AudioEventActData","AddMultiTagsActData","RemoveTagsByIdActData","SetWeakInterruptTypeActData","CharSkMorphActionData",
                          "HideCharPotentialEffectActData","CharWeaponShowActData","GlobalHideEffectSourceTagActData","GlobalShowEffectSourceTagActData",
                          "EntityHideEffectSourceTagActData","EntityShowEffectSourceTagActData","CameraBlendInActData","CameraBlendOutActData",
                          "CameraAddControlStateActData","CameraRemoveControlStateActData"})
        if (const auto type=b.type(space,name)) c.harmless.push_back(type);
}

Content Companions::read(const engine::Live &live,Object performance,float length) {
    std::vector<Action> steps;
    effectSteps.clear();
    const auto description=calls.description(performance);
    for (const auto offset:at.steps) {
        std::vector<Object> list;
        live.append(field(description,offset),list);
        for (const auto o:list) {
            if (flag(o,at.devOnly)) continue;
            const auto klass=live.object_class(o);
            Action a;
            a.delay=value<float>(o,at.delay);
            a.event=flag(o,at.event);
            if (std::find(calls.harmless.begin(),calls.harmless.end(),klass)!=calls.harmless.end()) a.kind=Action::Harmless;
            else if (klass==calls.partStep && !flag(o,at.allParts)) {
                a.kind=flag(o,at.partShown)?Action::ShowPart:Action::HidePart;
                a.index=value<int32_t>(o,at.part);
            } else if (klass==calls.effectStep || klass==calls.propStep || klass==calls.motionStep) {
                a.index=value<int32_t>(o,at.actor);
                if (klass==calls.motionStep) a.kind=Action::MoveProp;
                else if (klass==calls.propStep) a.kind=flag(o,at.propShown)?Action::ShowProp:Action::HideProp;
                else if (!flag(o,at.effectShown)) a.kind=Action::HideProp; // takes one away again
                else {
                    a.kind=flag(o,at.material)?Action::Material:Action::Effect;
                    a.onProp=value<int32_t>(o,at.holder)==3; // ActorType.TmpObject
                    effectSteps.push_back({a.index,a.delay,a.kind==Action::Material});
                }
            } else {
                a.kind=Action::Other;
                const auto name=calls.className?calls.className(klass):nullptr;
                a.name=name?short_name(name):"an unknown step";
            }
            steps.push_back(std::move(a));
        }
    }
    return content=understand(steps,length);
}
Object Companions::keep(const engine::Live &live,Object o) {
    if (o) kept.push_back(live.keep(o,false));
    return o;
}
void Companions::begin(const engine::Live &live,std::vector<Object> seats) {
    drop(live);
    places=std::move(seats);
    std::sort(places.begin(),places.end());
}
Companions::Seat Companions::seat_of(Object t) const {
    Seat out;
    for (int up=0;t && up<maxDepth;++up) {
        if (std::binary_search(places.begin(),places.end(),t)) {out.seat=t;return out;}
        out.top=t;
        t=calls.parent(t);
    }
    return {};
}
// Parents first, and in the same order for a copy. The places that the game
// makes for effects come and go, and are no part of a prop.
std::vector<Object> Companions::nodes_of(const engine::Live &live,Object top) const {
    std::vector<Object> nodes{top};
    for (size_t i=0;i<nodes.size();++i) {
        const int n=calls.childCount(nodes[i]);
        for (int c=0;c<n && nodes.size()<maxNodes;++c)
            if (const auto t=calls.child(nodes[i],c);!live.text(calls.name(t)).ends_with("Parent")) nodes.push_back(t);
    }
    return nodes;
}
void Companions::watch(const engine::Live &live,Object performance,motion::Take &take,bool opened) {
    for (auto &p:props) p.shown=false;
    const auto files=engine::field(calls.description(performance),at.cast);
    for (const auto &[index,owner]:entries<Object>(live,field(performance,at.props))) {
        if (!owner || !live.alive(field(owner,at.object)) || !calls.visible(owner)) continue;
        auto p=std::find_if(props.begin(),props.end(),[&](const Prop &known) {return known.owner==owner;});
        if (p==props.end()) {
            p=props.emplace(props.end());
            p->index=index;
            p->owner=owner;
            const auto seat=seat_of(calls.transform(field(owner,at.object)));
            p->top=seat.seat?seat.top:nullptr;
            if (p->top) {
                p->nodes=nodes_of(live,p->top);
                for (const auto n:p->nodes) keep(live,n);
                p->track=take.add(p->nodes.size());
                // The game closes the file with its performance.
                std::vector<Object> cast;
                live.append(files,cast);
                const auto hash=size_t(index)<cast.size()?value<int64_t>(cast[size_t(index)],at.file):0;
                if (hash) {
                    p->file=calls.load({hash},calls.prefabType,mainCategory);
                    p->open=true;
                    ++counts.files;
                }
            }
        }
        p->shown=true;
        if (!p->top || !opened) continue;
        pose.resize(p->nodes.size());
        for (size_t i=0;i<pose.size();++i) {
            if (!live.alive(p->nodes[i])) {p->lost=true;break;}
            calls.getLocal(p->nodes[i],&pose[i].position,&pose[i].rotation);
        }
        // It joins with the next frame: the first time there is no room yet.
        if (!p->lost) take.put(p->track,pose);
    }
    for (auto &p:props) if (!p.shown) p.lost=true;
}
float Companions::since(const motion::Take &take) const {
    float out=take.first();
    for (const auto &p:props) if (p.top && !p.lost) out=std::max(out,take.since(p.track));
    return out;
}
bool Companions::current(const Reference &r) const {
    if (!r.object || calls.uid(r.object)!=r.uid || calls.pooled(r.object) || calls.recycled(r.object)) return false;
    return calls.loading(r.object)==0 || calls.valid(r.object);
}
// An effect of particles that are all gone shows nothing any more.
bool Companions::showing(const engine::Live &live,Object effect) const {
    const auto body=field(effect,at.body);
    if (!live.alive(body)) return false;
    const auto found=calls.componentsIn(body,calls.particleType,false);
    const auto n=engine::length(found);
    for (size_t i=0;i<n;++i) if (const auto p=engine::elements<Object>(found)[i];live.alive(p) && calls.emits(p,false)) return true;
    return n==0;
}
Object Companions::copy_below(const engine::Live &live,Object top,Object seat,Weak &keep) {
    const auto copy=calls.copy(calls.gameObject(top),seat,false);
    if (!live.alive(copy)) return nullptr;
    keep=live.keep(copy,false);
    ++counts.copies;
    return copy;
}
std::optional<Companions::Refusal> Companions::take(const engine::Live &live,Object performance,const motion::Take &take,Object abilities,
                                                    Object modelComponent) {
    const auto refuse=[&](const char *why,bool lasting=false) {
        drop(live);
        return std::optional(Refusal{why,lasting});
    };
    holding=true;
    std::erase_if(props,[&](Prop &p) {
        if (!p.lost) return false;
        close(p);
        return true;
    });
    // The game's transforms and what stands for them from now on.
    std::unordered_map<Object,Object> instead;
    for (auto &p:props) {
        if (!p.top || p.nodes.size()>=maxNodes) return refuse("a prop stands on its own",true);
        const auto seat=seat_of(calls.transform(field(p.owner,at.object)));
        if (seat.top!=p.top) return refuse("a prop changed its place");
        if (!p.open || calls.failed(&p.file) || !calls.done(&p.file)) return refuse("the file of a prop is not at hand");
        p.copy=copy_below(live,p.top,seat.seat,p.keep);
        if (!p.copy) return refuse("a prop cannot be copied");
        p.copied=nodes_of(live,calls.transform(p.copy));
        for (const auto n:p.copied) keep(live,n);
        if (p.copied.size()!=p.nodes.size()) return refuse("a copied prop is another one");
        // The pose comes from the take, and nothing may be hit by it.
        const auto each=[&](Object type,const auto &call,bool on) {
            if (!type || !call) return;
            const auto found=calls.componentsIn(p.copy,type,true);
            for (size_t i=0;i<engine::length(found);++i) if (const auto o=engine::elements<Object>(found)[i];live.alive(o)) call(o,on);
        };
        each(calls.animatorType,calls.enable,false);
        each(calls.colliderType,calls.enableCollider,false);
        each(calls.bodyType,calls.setKinematic,true);
        calls.setActive(p.copy,false);
        p.shown=false;
        for (size_t i=0;i<p.nodes.size();++i) instead[p.nodes[i]]=p.copied[i];
    }
    for (const auto &[index,now]:entries<Reference>(live,performance?field(performance,at.effects):nullptr)) {
        const auto made=std::find_if(effectSteps.begin(),effectSteps.end(),[&](const Timed &t) {return t.index==index;});
        if (made!=effectSteps.end() && content.late(made->delay)) continue;
        if (!current(now) || calls.loading(now.object)!=1) continue;
        if (made!=effectSteps.end() && made->material) return refuse("changes the surface of the model",true);
        // One that stays where it was put is left behind anyway.
        const auto target=field(now.object,at.target);
        if (!live.alive(target) || !showing(live,now.object)) continue;
        Effect e;
        e.index=index;
        e.now=now;
        keep(live,now.object);
        e.name=live.text(field(now.object,at.name));
        e.offset=value<motion::Vec3>(now.object,at.offset);
        e.turns=flag(now.object,at.turns);
        const auto stand=[&](Object t) {
            const auto it=instead.find(t);
            return it!=instead.end()?it->second:std::binary_search(places.begin(),places.end(),t)?t:nullptr;
        };
        e.target=stand(target);
        if (!e.target) {
            // The game gives an effect with an offset a small object of its
            // own on the bone, and destroys it with the performance.
            const auto parent=calls.parent(target),seat=parent?stand(parent):nullptr;
            if (!seat || calls.childCount(target)) return refuse("an effect hangs on something unknown",true);
            Anchor anchor;
            anchor.object=copy_below(live,target,seat,anchor.keep);
            if (!anchor.object) return refuse("the place of an effect cannot be copied");
            anchors.push_back(anchor);
            e.target=keep(live,calls.transform(anchor.object));
        }
        if (const auto scale=field(now.object,at.scale);live.alive(scale)) e.scale=stand(scale);
        effects.push_back(std::move(e));
    }
    if (!content.parts.empty() && (!abilities || !modelComponent)) return refuse("the parts of the model cannot be reached");
    ability=keep(live,abilities);
    model=keep(live,modelComponent);
    for (const auto &[part,on]:content.parts) parts.push_back({part,on,calls.setPart(ability,part,on,0)});
    settledParts=parts.empty();
    return {};
}
void Companions::step(const engine::Live &live,Object performance,const motion::Take &take,float time,double now) {
    if (!holding) return;
    const auto shownNow=performance?entries<Object>(live,field(performance,at.props)):std::vector<std::pair<int,Object>>{};
    for (auto &p:props) {
        if (!live.alive(p.copy)) continue;
        pose.resize(p.copied.size());
        take.sample(p.track,time,pose);
        for (size_t i=0;i<pose.size();++i) calls.setLocal(p.copied[i],pose[i].position,pose[i].rotation);
        // The copy shows once the game's own does not.
        const bool there=std::any_of(shownNow.begin(),shownNow.end(),[&](const auto &s) {
            return s.second==p.owner && live.alive(field(p.owner,at.object)) && calls.visible(p.owner);
        });
        if (p.shown!=there) continue;
        calls.setActive(p.copy,p.shown=!there);
    }
    for (auto &e:effects) {
        const bool lives=current(e.now);
        if (!e.target || (lives && calls.loading(e.now.object)==0)) continue;
        // The file cannot be read. It would fail again.
        if (e.own && calls.uid(e.now.object)==e.now.uid && calls.loading(e.now.object)==2) {e.target=nullptr;continue;}
        if (lives && (flag(e.now.object,at.loops) || value<float>(e.now.object,at.left)>overlap)) continue;
        if (e.own && now-e.made<rest) continue;
        Object manager{};
        live.fields.field_static_get_value(calls.effects,&manager);
        if (!manager) continue;
        if (e.own) e.before=e.now;
        e.now=calls.effect(manager,live.api.string_new(e.name.c_str()),e.target,e.turns,e.offset,live.alive(e.scale)?e.scale:nullptr,nullptr);
        keep(live,e.now.object);
        e.own=true;
        e.made=now;
        ++counts.effects;
    }
    // Effects that belong to the end would show a landing that does not come.
    if (performance) for (const auto &[index,effect]:entries<Reference>(live,field(performance,at.effects))) {
        const bool late=std::any_of(effectSteps.begin(),effectSteps.end(),[&](const Timed &t) {return t.index==index && content.late(t.delay);});
        if (!late || !current(effect)) continue;
        calls.finish(effect.object,true,true);
        ++counts.ended;
    }
    // The newest request for a part counts. The game makes its last ones
    // before its performance is over.
    if (!settledParts) {
        for (auto &p:parts) p.request=calls.setPart(ability,p.number,p.on,p.request);
        settledParts=!performance;
    }
}
void Companions::close(Prop &p) {
    if (!p.open) return;
    p.open=false;
    ++counts.closed;
    calls.dispose(&p.file);
}
void Companions::drop(const engine::Live &live,bool there) {
    holding=false;
    // What fails here is gone already, and must not keep the rest.
    const auto attempt=[](auto work) {try {work();} catch (...) {}};
    for (const auto &e:effects) if (e.own)
        for (const auto &made:{e.now,e.before}) attempt([&] {if (current(made)) calls.finish(made.object,false,true);});
    effects.clear();
    const auto destroy=[&](Object object,Weak &keep) {
        if (!keep) return;
        ++counts.destroyed;
        attempt([&] {if (live.alive(object)) calls.destroy(object);});
        live.api.gchandle_free(keep);
        keep=0;
    };
    for (auto &p:props) {
        const bool copied=p.keep!=0;
        destroy(p.copy,p.keep);
        if (copied && p.open) leaving.push_back({p.file,lingerFrames});
        else attempt([&] {close(p);});
    }
    props.clear();
    for (auto &a:anchors) destroy(a.object,a.keep);
    anchors.clear();
    if (there) for (const auto &p:parts) attempt([&] {calls.releasePart(model,p.request);});
    parts.clear();
    ability=model=nullptr;
    for (const auto h:kept) if (h) live.api.gchandle_free(h);
    kept.clear();
}
void Companions::idle() {
    std::erase_if(leaving,[&](Leaving &l) {
        if (--l.frames>0) return false;
        ++counts.closed;
        try {calls.dispose(&l.file);} catch (...) {}
        return true;
    });
}
}
