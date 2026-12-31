#include "engine_material.h"
#include "live_scene.h"
#include "material_lease.h"
#include "squad_fx.h"
#include "world_tick.h"
#include "script/scripts.h"
#include <algorithm>
#include <cstring>
#include <new>
#include <ostream>

namespace ef::materials {
namespace {
using namespace il2cpp;
using engine::Binder;
using engine::Call;
using Property=EngineMaterial::Property;
constexpr uint64_t scanInterval=250;
constexpr unsigned failureLimit=30;
struct Color {float r,g,b,a;};

// A property as the engine wants it named. The table only grows, so its
// indices outlive a reload.
struct Key {
    Property property;
    int32_t id{};
    // Strong: the name of a keyword or pass.
    Object text{};
};
// A private material and the renderer it was made for.
struct Copy {
    Weak renderer{},helper{};
    // Strong until the renderer is gone. The material itself is left to the
    // game's unloading of unused assets, as a clone of the model can share it.
    Weak material{};
    unsigned slot{};
    std::string mesh;
    std::vector<size_t> rules;
    Lease lease;
};

struct Fx {
    uid::UnityApi api;
    Fields fields;
    engine::Link link;
    engine::Notes notes;
    live::Access scene;
    live::Squad squad;
    live::Displays displays;
    live::Renderers renderers;
    live::Helpers helpers;
    Call<void(Object,float)> tick;
    Call<Object(Object)> helper;
    Call<void(Object,Object,int32_t)> setValue;
    Call<void(Object,Object)> copy,setName;
    Call<int32_t(Object)> propertyId;
    Call<bool(Object,int32_t)> has;
    Call<float(Object,int32_t)> getFloat;
    Call<void(Object,int32_t,float)> setFloat;
    Call<Color(Object,int32_t)> getColor,getVector;
    Call<void(Object,int32_t,Color)> setColor,setVector;
    Call<bool(Object,Object)> keywordOn;
    Call<void(Object,Object)> keywordEnable,keywordDisable;
    Call<void(Object,Object,bool)> setPass;
    Call<int32_t(Object)> getQueue;
    Call<void(Object,int32_t)> setQueue;
    Object materialClass{};
    Object (*create)(Object){};
    Weak (*keep)(Object,bool){};
    // Copies the game made of a private material while an effect plays:
    // EntityRenderHelper.m_rendererAndMaterialController,
    // .m_meshMaterialController, .m_meshMaterialDatas.
    struct {
        size_t controller=SIZE_MAX,meshes=SIZE_MAX,groups=SIZE_MAX;
        bool usable{};
    } effect;
    bool menus{},pausedFrames{};
    std::atomic<bool> broken{};
    // Published by the render thread under guard.
    std::mutex guard;
    std::vector<EngineMaterial> publishedRules;
    std::vector<EngineMaterialValue> publishedValues;
    unsigned publishedLayout{};
    std::atomic<unsigned> revision{};
    // Render thread only.
    bool dirty{},hidden{};
    uint64_t seen{};
    size_t ruleCount{};
    // Main thread only.
    unsigned applied{},layout{},failing{};
    // Values were taken over but not yet written, or rules not yet matched.
    bool stale{},unresolved{};
    std::vector<EngineMaterial> rules;
    std::vector<EngineMaterialValue> values;
    // Indices into keys, per rule and property.
    std::vector<std::vector<size_t>> ruleKeys;
    std::vector<Key> keys;
    std::vector<Copy> copies;
    // Helpers whose renderers were compared with the current rules.
    std::vector<Weak> checked;
    std::vector<Want> wants;
    uint64_t nextScan{};
    // Report.
    std::atomic<unsigned> activeRules{},copyCount{},heldCount{};
    std::atomic<uint64_t> writes{},effectWrites{},refreshed{},failures{};
    struct Snapshot {
        int state{};
        size_t rules{};
        unsigned active{},copies{},held{};
        uint64_t refreshed{},failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Fx &fx() {static auto *s=new Fx;return *s;}

bool unreadable(const Fx &s,size_t key) {return s.keys[key].property.kind==Property::Pass;}

bool read(Fx &s,Object material,size_t index,Value &out) {
    const auto &key=s.keys[index];
    auto store=[&](const Color &c) {out={c.r,c.g,c.b,c.a};};
    switch (key.property.kind) {
    case Property::Keyword: out[0]=s.keywordOn(material,key.text)?1.f:0.f;return true;
    case Property::Queue: out[0]=float(s.getQueue(material));return true;
    case Property::Pass: return false;
    default: break;
    }
    if (!s.has(material,key.id)) {
        s.notes.add("Engine materials: "+s.scene.name_of(material)+" has no "+key.property.name);
        return false;
    }
    if (key.property.kind==Property::Float) out[0]=s.getFloat(material,key.id);
    else store(key.property.kind==Property::Color?s.getColor(material,key.id):s.getVector(material,key.id));
    return true;
}
void store(const Fx &s,Object material,const Key &key,const Value &v) {
    const Color all{v[0],v[1],v[2],v[3]};
    switch (key.property.kind) {
    case Property::Float: s.setFloat(material,key.id,v[0]);break;
    case Property::Color: s.setColor(material,key.id,all);break;
    case Property::Vector: s.setVector(material,key.id,all);break;
    case Property::Keyword: v[0]?s.keywordEnable(material,key.text):s.keywordDisable(material,key.text);break;
    case Property::Pass: s.setPass(material,key.text,v[0]!=0);break;
    case Property::Queue: s.setQueue(material,int32_t(v[0]));break;
    }
}

// Collections of the game are generic classes without entries of their
// own to rely on, so their methods go through the runtime.
Object method_of(const Fx &s,Object collection,const char *name,uint32_t parameters) {
    for (auto klass=s.renderers.objectClass(collection);klass;klass=s.api.class_get_parent(klass)) {
        Object iter{};
        while (const auto method=s.api.class_get_methods(klass,&iter))
            if (!std::strcmp(s.api.method_get_name(method),name) && s.api.method_get_param_count(method)==parameters) return method;
    }
    return nullptr;
}
bool ask(const Fx &s,Object collection,const char *name,Object *args,uint32_t parameters) {
    const auto method=collection?method_of(s,collection,name,parameters):nullptr;
    Object error{};
    const auto answer=method?s.api.runtime_invoke(method,collection,args,&error):nullptr;
    const auto value=answer && !error?s.api.object_unbox(answer):nullptr;
    return value && *static_cast<const bool *>(value);
}
Object field_of(const Fx &s,Object o,const char *name) {
    return o?s.fields.class_get_field_from_name(s.renderers.objectClass(o),name):nullptr;
}
int32_t count_of(const Fx &s,Object collection,const char *name) {
    int32_t n=0;
    if (const auto f=field_of(s,collection,name))
        std::memcpy(&n,static_cast<char *>(collection)+s.fields.field_get_offset(f),sizeof(n));
    return n;
}
Object member(const Fx &s,Object o,const char *name) {
    const auto f=field_of(s,o,name);
    return f?engine::field(o,s.fields.field_get_offset(f)):nullptr;
}

// While an effect plays, the renderer shows a copy the game made of ours.
// It gets the new value too, unless the effect itself drives that property.
void store_in_effects(Fx &s,Object helper,Object material,const Key &key,const Value &value) {
    if (!s.effect.usable || !helper) return;
    const auto groups=engine::field(engine::field(engine::field(helper,s.effect.controller),s.effect.meshes),s.effect.groups);
    const auto n=std::min(count_of(s,groups,"_size"),64);
    if (n<=0) return;
    const auto array=member(s,groups,"_items");
    for (int32_t i=0;array && i<n;++i) {
        const auto group=s.scene.valueAt(array,i);
        const auto made=member(s,group,"src2dstMaterialDict");
        if (count_of(s,made,"_count")<=0) continue;
        Object twin{};
        Object find[]{material,&twin};
        if (!ask(s,made,"TryGetValue",find,2) || !s.scene.alive(twin)) continue;
        const auto kind=key.property.kind;
        const auto driven=kind==Property::Float?member(s,group,"floatProperties"):
            kind==Property::Color || kind==Property::Vector?member(s,group,"vectorProperties"):
            kind==Property::Keyword?member(s,group,"keywordStates"):nullptr;
        int32_t id=key.id;
        Object named[]{kind==Property::Keyword?key.text:static_cast<Object>(&id)};
        if (driven && ask(s,driven,"ContainsKey",named,1)) continue;
        store(s,twin,key,value);
        s.effectWrites.fetch_add(1,std::memory_order_relaxed);
    }
}

void update(Fx &s,Copy &c) {
    const auto material=s.scene.target(c.material);
    if (!material) return;
    s.wants.clear();
    for (const auto r:c.rules) if (s.values[r].active)
        for (size_t p=0;p<s.ruleKeys[r].size();++p) s.wants.push_back({s.ruleKeys[r][p],s.values[r].values[p]});
    if (s.wants.empty() && c.lease.empty()) return;
    const auto helper=s.scene.target(c.helper);
    c.lease.apply(s.wants,[&](size_t key,Value &out){return read(s,material,key,out);},[&](size_t key,const Value &value) {
        store(s,material,s.keys[key],value);
        s.writes.fetch_add(1,std::memory_order_relaxed);
        store_in_effects(s,helper,material,s.keys[key],value);
    },[&](size_t key){return unreadable(s,key);});
}

size_t key_of(Fx &s,const Property &property) {
    for (size_t i=0;i<s.keys.size();++i) if (s.keys[i].property==property) return i;
    Key key{property};
    if (property.kind!=Property::Queue) {
        key.text=s.api.string_new(property.name.c_str());
        // A name without a handle could be collected under the next call.
        if (!key.text || !s.keep(key.text,false)) throw std::bad_alloc();
        if (!property.switches()) key.id=s.propertyId(key.text);
    }
    s.keys.push_back(std::move(key));
    return s.keys.size()-1;
}

std::string mesh_name(const Fx &s,Object r) {
    const auto mesh=s.renderers.mesh(s.scene,r);
    auto name=s.scene.alive(mesh)?s.scene.name_of(mesh):std::string();
    constexpr std::string_view instance=" Instance";
    if (name.ends_with(instance)) name.resize(name.size()-instance.size());
    return name;
}
std::vector<size_t> matching(const Fx &s,const std::string &mesh) {
    std::vector<size_t> found;
    if (!mesh.empty()) for (size_t i=0;i<s.rules.size();++i)
        if (std::any_of(s.rules[i].meshes.begin(),s.rules[i].meshes.end(),[&](const auto &m){return live::same_name(m,mesh);}))
            found.push_back(i);
    return found;
}
std::vector<size_t> for_slot(const Fx &s,const std::vector<size_t> &rules,unsigned slot) {
    std::vector<size_t> found;
    for (const auto i:rules) if (s.rules[i].slot==slot) found.push_back(i);
    return found;
}
Copy *copy_of(Fx &s,Object material) {
    for (auto &c:s.copies) if (material && s.api.gchandle_get_target(c.material)==material) return &c;
    return nullptr;
}

// Gives the renderer its own materials in the slots some rule names. A
// renderer the game reuses keeps the ones it has.
void capture(Fx &s,Object helper,Object r) {
    const auto mesh=mesh_name(s,r);
    const auto rules=matching(s,mesh);
    if (rules.empty()) return;
    const auto materials=s.renderers.materials(r);
    const auto slots=materials?unsigned(s.scene.length(materials)):0;
    bool changed=false;
    std::vector<unsigned> done;
    for (const auto i:rules) {
        const auto slot=s.rules[i].slot;
        if (std::find(done.begin(),done.end(),slot)!=done.end()) continue;
        done.push_back(slot);
        const auto original=slot<slots?s.scene.valueAt(materials,int32_t(slot)):nullptr;
        if (!s.scene.alive(original)) {
            s.notes.add("Engine materials: "+mesh+" has no material in slot "+std::to_string(slot));
            continue;
        }
        auto *copy=copy_of(s,original);
        if (!copy) {
            const auto made=s.create(s.materialClass);
            const auto handle=made?s.keep(made,false):0;
            if (!handle) continue;
            s.copy(made,original);
            // The game tells some materials apart by name.
            s.setName(made,s.scene.name(original));
            s.setValue(materials,made,int32_t(slot));
            copy=&s.copies.emplace_back();
            copy->material=handle;
            copy->slot=slot;
            changed=true;
        }
        if (const auto user=s.scene.target(copy->renderer);user && user!=r) continue;
        s.scene.watch(copy->renderer,r);
        s.scene.watch(copy->helper,helper);
        copy->mesh=mesh;
        copy->rules=for_slot(s,rules,slot);
    }
    if (changed) {
        s.renderers.setMaterials(r,materials);
        s.notes.add("Engine materials "+mesh+" slots="+std::to_string(slots)+" sections="+std::to_string(rules.size()));
    }
    for (auto &c:s.copies) if (s.scene.target(c.renderer)==r) update(s,c);
    s.copyCount.store(unsigned(s.copies.size()),std::memory_order_relaxed);
}

void take(Fx &s,unsigned revision) {
    {
        std::lock_guard lock(s.guard);
        if (s.layout!=s.publishedLayout) {
            s.layout=s.publishedLayout;
            s.rules=s.publishedRules;
            s.failing=0;
            s.unresolved=true;
            for (auto &w:s.checked) s.scene.drop(w);
            s.checked.clear();
            s.nextScan=0;
        }
        s.values=s.publishedValues;
    }
    if (s.unresolved) {
        s.ruleKeys.clear();
        for (auto &c:s.copies) c.rules.clear();
        for (const auto &rule:s.rules) {
            auto &keys=s.ruleKeys.emplace_back();
            for (const auto &p:rule.properties) keys.push_back(key_of(s,p));
        }
        for (auto &c:s.copies) c.rules=for_slot(s,matching(s,c.mesh),c.slot);
        s.unresolved=false;
    }
    s.applied=revision;
    s.stale=true;
    s.activeRules.store(unsigned(std::count_if(s.values.begin(),s.values.end(),[](const auto &v){return v.active;})),
                        std::memory_order_relaxed);
}

// Before the game collects the renderers of a model.
void collecting(Object self) {
    auto &s=fx();
    if (!self || !s.link.on_main() || s.broken.load(std::memory_order_relaxed)) return;
    try {
        if (const auto revision=s.revision.load(std::memory_order_acquire);revision!=s.applied) take(s,revision);
        if (s.rules.empty()) return;
        s.renderers.visit(s.scene,self,[&](Object r){capture(s,self,r);});
    } catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}
void display_awake(Object self) {
    auto &s=fx();
    if (!self || s.rules.empty() || !s.link.on_main()) return;
    try {s.displays.awake(s.scene,self);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}

// A model that was there before the rules. The game itself can collect a
// model anew, which leads back to collecting.
void refresh(Fx &s,Object helper) {
    if (!s.helpers.ready(s.scene,helper) ||
        std::any_of(s.checked.begin(),s.checked.end(),[&](Weak w){return s.scene.target(w)==helper;})) return;
    s.scene.watch(s.checked.emplace_back(),helper);
    bool wanted=false;
    s.renderers.visit(s.scene,helper,[&](Object r) {
        if (wanted) return;
        for (const auto i:matching(s,mesh_name(s,r))) {
            const auto materials=s.renderers.materials(r);
            const auto slot=int32_t(s.rules[i].slot);
            const auto now=materials && slot<s.scene.length(materials)?s.scene.valueAt(materials,slot):nullptr;
            // An effect may show another material than the helper knows.
            const bool ours=std::any_of(s.copies.begin(),s.copies.end(),[&](const auto &c) {
                return c.slot==unsigned(slot) && s.scene.target(c.renderer)==r;
            });
            wanted|=now && !ours;
        }
    });
    if (!wanted) return;
    // Handles of added materials do not survive.
    squad::detach_outline();
    s.helpers.collect(helper);
    s.refreshed.fetch_add(1,std::memory_order_relaxed);
}

void scan(Fx &s) {
    std::erase_if(s.copies,[&](Copy &c) {
        if (s.scene.target(c.renderer)) return false;
        s.scene.drop(c.renderer);
        s.scene.drop(c.helper);
        s.scene.drop(c.material);
        return true;
    });
    s.copyCount.store(unsigned(s.copies.size()),std::memory_order_relaxed);
    if (s.rules.empty()) return;
    std::erase_if(s.checked,[&](Weak &w) {
        if (s.scene.target(w)) return false;
        s.scene.drop(w);
        return true;
    });
    // Collecting runs the game's code, so list the models first.
    std::vector<Object> found;
    s.squad.visit([&](Object com){if (const auto h=s.helper(com)) found.push_back(h);});
    if (s.menus) s.displays.visit(s.scene,[&](Object display) {
        if (const auto h=engine::field(display,s.helpers.ofDisplay)) found.push_back(h);
    });
    for (const auto h:found) refresh(s,h);
}

void tick(void *,float) {
    auto &s=fx();
    if (!s.link.on_main() || s.broken.load(std::memory_order_relaxed)) return;
    const auto revision=s.revision.load(std::memory_order_acquire);
    if (revision==s.applied && !s.stale && s.rules.empty() && s.copies.empty()) return;
    try {
        if (revision!=s.applied) take(s,revision);
        if (s.stale) {
            s.stale=false;
            unsigned held=0;
            for (auto &c:s.copies) {update(s,c);held+=unsigned(c.lease.size());}
            s.heldCount.store(held,std::memory_order_relaxed);
        }
        if (const auto now=GetTickCount64();now>=s.nextScan) {
            s.nextScan=now+scanInterval;
            scan(s);
        }
        s.failing=0;
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        if (++s.failing<failureLimit) return;
        s.broken=true;
        s.notes.add("Engine materials stopped after repeated failures");
    }
}

bool discover(Binder &b) {
    auto &s=fx();
    constexpr int arrayObject=28;
    s.scene.bind(b);
    s.renderers.bind(b);
    const auto object=b.type("UnityEngine","Object"),material=b.type("UnityEngine","Material");
    s.materialClass=material;
    b.call(s.setValue,b.type("System","Array"),"SetValue",Void,{{arrayObject},{Int32}});
    b.call(s.setName,object,"set_name",Void,{{String}});
    b.call(s.propertyId,b.type("UnityEngine","Shader"),"PropertyToID",Int32,{{String}},true);
    b.call(s.has,material,"HasProperty",Boolean,{{Int32}});
    b.call(s.getFloat,material,"GetFloat",Float,{{Int32}});
    b.call(s.setFloat,material,"SetFloat",Void,{{Int32},{Float}});
    b.call(s.getColor,material,"GetColor",ValueType,{{Int32}});
    b.call(s.setColor,material,"SetColor",Void,{{Int32},{ValueType}});
    b.call(s.getVector,material,"GetVector",ValueType,{{Int32}});
    b.call(s.setVector,material,"SetVector",Void,{{Int32},{ValueType}});
    b.call(s.keywordOn,material,"IsKeywordEnabled",Boolean,{{String}});
    b.call(s.keywordEnable,material,"EnableKeyword",Void,{{String}});
    b.call(s.keywordDisable,material,"DisableKeyword",Void,{{String}});
    b.call(s.setPass,material,"SetShaderPassEnabled",Void,{{String},{Boolean}});
    b.call(s.getQueue,material,"get_renderQueue",Int32,{});
    b.call(s.setQueue,material,"set_renderQueue",Void,{{Int32}});
    b.exported(s.create,"il2cpp_object_new");
    b.exported(s.keep,"il2cpp_gchandle_new");
    // Material(Material): the other constructors take a Shader or a string.
    Object (*classOf)(Object){};
    if (material && b.exported(classOf,"il2cpp_class_from_type")) {
        Object iter{};
        while (const auto method=b.api.class_get_methods(material,&iter))
            if (!std::strcmp(b.api.method_get_name(method),".ctor") && b.api.method_get_param_count(method)==1 &&
                classOf(b.api.method_get_param(method,0))==material) s.copy.info=method;
        s.copy.fn=reinterpret_cast<decltype(s.copy.fn)>(entry(s.copy.info,b.game));
        if (!s.copy) b.lack("Material.ctor(Material)");
    }
    b.call(s.tick,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (!s.link.missing.empty()) return false;
    // The rest is optional: values during effects, models that were loaded
    // before the rules, menu characters and paused frames.
    std::string lacking;
    b.missing=&lacking;
    const auto controller=b.type("Beyond.Rendering","EntityRenderHelperMaterialController");
    // A nested class is found through the field that holds it.
    const auto inner=controller?b.fields.class_get_field_from_name(controller,"m_meshMaterialController"):nullptr;
    const auto meshes=inner && classOf?classOf(b.fields.field_get_type(inner)):nullptr;
    s.effect.controller=b.offset(b.type("Beyond.Gameplay.View","EntityRenderHelper"),"m_rendererAndMaterialController");
    s.effect.meshes=b.offset(controller,"m_meshMaterialController");
    s.effect.groups=b.offset(meshes,"m_meshMaterialDatas");
    s.effect.usable=lacking.empty() && s.effect.groups!=SIZE_MAX;
    if (!s.effect.usable) s.notes.add("Engine materials keep their values during effects: "+lacking);
    b.missing=&s.link.missing;
    s.squad.bind(b);
    b.call(s.helper,b.type("Beyond.Gameplay.View","BaseModelComponent"),"get_entityRenderHelper",Class,{});
    if (!s.link.missing.empty() || !s.helpers.bind(b,models::Materials,&collecting)) return false;
    if (!world::attach(reinterpret_cast<void *>(s.tick.fn),world::Materials,&tick)) {
        b.lack("TailLateTick hook");
        return false;
    }
    lacking.clear();
    b.missing=&lacking;
    s.menus=s.displays.bind(b,models::Materials,&display_awake);
    if (!s.menus) s.notes.add("Engine materials: menu characters change when they load ("+lacking+')');
    Call<void(Object)> frame;
    b.call(frame,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    s.pausedFrames=world::attach_paused(reinterpret_cast<void *>(frame.fn),world::Materials);
    return true;
}
}

void configure(const Scripts &scripts,std::ostream &log) {
    auto &s=fx();
    const auto before=s.ruleCount;
    s.ruleCount=scripts.engine().materials.size();
    if (!before && !s.ruleCount) return;
    log<<"Engine materials sections="<<s.ruleCount<<'\n';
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
    if (!s.dirty && state.materialRevision==s.seen && hidden==s.hidden) return;
    {
        std::lock_guard lock(s.guard);
        if (s.dirty) {
            s.publishedRules=state.materials;
            ++s.publishedLayout;
        }
        s.publishedValues=state.materialValues;
        if (hidden) for (auto &v:s.publishedValues) v.active=false;
    }
    s.dirty=false;
    s.hidden=hidden;
    s.seen=state.materialRevision;
    s.revision.fetch_add(1,std::memory_order_release);
}

void on_frame() {
    auto &s=fx();
    s.link.on_frame(s.api,s.fields,&discover);
}

void report(std::ostream &log) {
    auto &s=fx();
    s.notes.write(log);
    const Fx::Snapshot now{s.link.state.load(),s.ruleCount,s.activeRules.load(),s.copyCount.load(),s.heldCount.load(),
        s.refreshed.load(),s.failures.load()};
    if (now==s.reported) return;
    s.reported=now;
    log<<"Engine materials "<<engine::label(now.state)<<" sections="<<now.rules<<" active="<<now.active<<" copies="<<now.copies
       <<" held="<<now.held<<" writes="<<s.writes.load()<<" effectWrites="<<s.effectWrites.load()<<" refreshed="<<now.refreshed
       <<" failures="<<now.failures;
    if (s.link.ready()) log<<" menus="<<s.menus<<" pausedFrames="<<s.pausedFrames;
    if (now.state==engine::Link::Unavailable && !s.link.missing.empty()) log<<" missing="<<s.link.missing;
    log<<std::endl;
}
}
