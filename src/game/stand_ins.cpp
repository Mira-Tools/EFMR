#include "stand_ins.h"
#include "motion/cast.h"

namespace ef::stand_ins {
using namespace il2cpp;
namespace {
constexpr const char *folder="assets/beyond/dynamicassets/gameplay/actors/postmodels/characters/";
constexpr uint8_t mainCategory=0; // Beyond.Resource.RootCategory.Main
// Renderers of the last picture may still use the meshes of a copy.
constexpr int lingerFrames=5;
}
std::string path_of(std::string_view prefab) {
    std::string out(folder);
    for (const char c:prefab) out+=c>='A' && c<='Z'?char(c+32):c;
    return out+".prefab";
}

void Troupe::bind(engine::Binder &b) {
    missing.clear();
    auto &c=calls;
    const auto needed=b.missing;
    b.missing=&missing;
    const auto resources=b.type("Beyond.Resource","ResourceManager"),path=b.type("Beyond.Resource","StringPathHash");
    const auto loader=b.type("Beyond.Resource","I18NAssetLoader"),handle=b.type("Beyond.Resource","FAssetProxyHandle");
    const auto object=b.type("UnityEngine","Object"),objects=b.type("UnityEngine","GameObject"),component=b.type("UnityEngine","Component");
    const auto transforms=b.type("UnityEngine","Transform"),behaviour=b.type("UnityEngine","Behaviour");
    const auto collider=b.type("UnityEngine","Collider"),animator=b.type("UnityEngine","Animator"),renderer=b.type("UnityEngine","Renderer");
    const auto solver=b.type("RootMotion","SolverManager");
    b.call(c.exists,resources,"CheckExists",Boolean,{{String},integer},true);
    b.call(c.hash,path,"CreateStringPathHash",ValueType,{{String}},true);
    b.call(c.load,loader,"LoadAsync",ValueType,{{ValueType},{Class},integer},true);
    b.call(c.get,handle,"Get",Class,{});
    b.call(c.done,handle,"get_isDone",Boolean,{});
    b.call(c.failed,handle,"get_hasError",Boolean,{});
    b.call(c.dispose,handle,"Dispose",Void,{});
    b.call(c.copy,object,"Instantiate",Class,{{Class},{ValueType},{ValueType}},true);
    b.call(c.destroy,object,"Destroy",Void,{{Class}},true);
    b.call(c.setActive,objects,"SetActive",Void,{{Boolean}});
    b.call(c.componentsIn,objects,"GetComponentsInChildren",29,{{Class},{Boolean}});
    b.call(c.transform,objects,"get_transform",Class,{});
    b.call(c.gameObject,component,"get_gameObject",Class,{});
    b.call(c.setPose,transforms,"SetPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(c.enableCollider,collider,"set_enabled",Void,{{Boolean}});
    b.call(c.enable,behaviour,"set_enabled",Void,{{Boolean}});
    b.call(c.setController,animator,"set_runtimeAnimatorController",Void,{{Class}});
    b.call(c.setCulling,animator,"set_cullingMode",Void,{integer});
    c.prefabType=b.type_object(objects);
    c.colliderType=b.type_object(collider);
    c.animatorType=b.type_object(animator);
    c.rendererType=b.type_object(renderer);
    c.solverTypes={b.type_object(solver)};
    b.missing=needed;
    // A copy is less like the others without these, but it can dance.
    const engine::Binder::Part part(b);
    const auto body=b.type("UnityEngine","Rigidbody"),group=b.type("UnityEngine","LODGroup");
    for (const auto type:{b.type("RootMotion.FinalIK","Grounder"),b.type("Beyond.Gameplay.View.Animation.IK","IKRiggingBase")})
        if (const auto t=b.type_object(type)) c.solverTypes.push_back(t);
    b.call(c.setKinematic,body,"set_isKinematic",Void,{{Boolean}});
    b.call(c.setRootMotion,animator,"set_applyRootMotion",Void,{{Boolean}});
    b.call(c.forceLod,group,"ForceLOD",Void,{{Int32}});
    b.call(c.layer,objects,"get_layer",Int32,{});
    b.call(c.setLayer,objects,"set_layer",Void,{{Int32}});
    b.call(c.mask,renderer,"get_renderingLayerMask",9,{});
    b.call(c.setMask,renderer,"set_renderingLayerMask",Void,{{9}});
    c.bodyType=b.type_object(body);
    c.groupType=b.type_object(group);
}
Look Troupe::look(Object renderer) const {
    Look out;
    if (!renderer) return out;
    if (calls.layer) out.layer=calls.layer(calls.gameObject(renderer));
    if (calls.mask) out.mask=calls.mask(renderer);
    return out;
}
void Troupe::fail(Actor &a,const char *why) {
    a.phase=Failed;
    a.why=why;
    ++counts.failures;
    if (a.open) close(a.file);
    a.open=false;
}
void Troupe::close(asset::Handle &file) {
    ++counts.released;
    try {calls.dispose(&file);} catch (...) {++counts.failures;}
    file={};
}
void Troupe::call(const engine::Live &live,std::span<const std::string> prefabs,const Look &look,uint64_t now) {
    dismiss(live);
    style=look;
    for (const auto &prefab:prefabs) {
        if (cast.size()==motion::maxStandIns) break;
        auto &a=cast.emplace_back();
        a.prefab=prefab;
        a.since=now;
        if (!missing.empty()) {fail(a,"not available in this version of the game");continue;}
        try {
            const auto path=live.api.string_new(path_of(prefab).c_str());
            if (!path || !calls.exists(path,mainCategory)) {fail(a,"no such character");continue;}
            a.file=calls.load(calls.hash(path),calls.prefabType,mainCategory);
            a.open=true;
            ++counts.loads;
        } catch (...) {fail(a,"load failed");}
    }
}
// Nothing of the copy may act on its own: it has no character behind it.
bool Troupe::prepare(const engine::Live &live,Object object) {
    const auto each=[&](Object type,auto work) {
        if (!type) return;
        const auto found=calls.componentsIn(object,type,true);
        for (size_t i=0;i<engine::length(found);++i)
            if (const auto o=engine::elements<Object>(found)[i];live.alive(o)) work(o);
    };
    each(calls.colliderType,[&](Object o) {calls.enableCollider(o,false);});
    if (calls.setKinematic) each(calls.bodyType,[&](Object o) {calls.setKinematic(o,true);});
    for (const auto type:calls.solverTypes) each(type,[&](Object o) {calls.enable(o,false);});
    bool animated{};
    // Cloth counts on a running animator. Without a controller it writes no
    // bone.
    each(calls.animatorType,[&](Object o) {
        calls.setController(o,nullptr);
        if (calls.setRootMotion) calls.setRootMotion(o,false);
        calls.setCulling(o,0);
        calls.enable(o,true);
        animated=true;
    });
    each(calls.rendererType,[&](Object o) {
        if (calls.setLayer && style.layer>=0) calls.setLayer(calls.gameObject(o),style.layer);
        if (calls.setMask && style.mask) calls.setMask(o,style.mask);
    });
    // Mods may replace the finest level only.
    if (calls.forceLod) each(calls.groupType,[&](Object o) {calls.forceLod(o,0);});
    return animated;
}
void Troupe::step(const engine::Live &live,uint64_t now) {
    std::erase_if(leaving,[&](Leaving &l) {
        if (--l.frames>0) return false;
        close(l.file);
        return true;
    });
    bool copied{};
    for (auto &a:cast) {
        if (a.phase==Loading) {
            bool ready{};
            try {
                if (calls.failed(&a.file)) {fail(a,"load failed");continue;}
                ready=calls.done(&a.file);
            } catch (...) {fail(a,"load failed");continue;}
            if (ready) a.phase=Loaded;
            else if (now-a.since>patience) fail(a,"load took too long");
        }
        if (a.phase!=Loaded || copied) continue;
        copied=true;
        Object object{};
        bool usable{};
        try {
            if (const auto prefab=calls.get(&a.file);live.alive(prefab)) object=calls.copy(prefab,{},{0,0,0,1});
            if (live.alive(object)) {
                a.keep=live.keep(object,false);
                ++counts.copies;
                usable=prepare(live,object);
                calls.setActive(object,false);
            }
        } catch (...) {usable=false;}
        if (usable) {
            a.object=object;
            a.phase=Standing;
            continue;
        }
        if (a.keep) {
            ++counts.destroyed;
            try {calls.destroy(object);} catch (...) {++counts.failures;}
            live.api.gchandle_free(a.keep);
            a.keep=0;
            // As in dismiss: the file outlives the copy by some frames.
            leaving.push_back({a.file,lingerFrames});
            a.open=false;
        }
        fail(a,"no usable model");
    }
}
bool Troupe::settled() const {
    for (const auto &a:cast) if (a.phase==Loading || a.phase==Loaded) return false;
    return true;
}
void Troupe::show(const engine::Live &live,size_t i) {
    if (i<cast.size() && cast[i].phase==Standing && live.alive(cast[i].object)) calls.setActive(cast[i].object,true);
}
void Troupe::place(const engine::Live &live,size_t i,const motion::Transform &pose) {
    if (i<cast.size() && cast[i].phase==Standing && live.alive(cast[i].object))
        calls.setPose(calls.transform(cast[i].object),pose.position,pose.rotation);
}
void Troupe::dismiss(const engine::Live &live) {
    for (auto &a:cast) {
        const bool copied=a.keep!=0;
        if (copied) {
            ++counts.destroyed;
            if (live.alive(a.object)) try {calls.destroy(a.object);} catch (...) {++counts.failures;}
            live.api.gchandle_free(a.keep);
        }
        if (!a.open) continue;
        if (copied) leaving.push_back({a.file,lingerFrames});
        else close(a.file);
    }
    cast.clear();
}
}
