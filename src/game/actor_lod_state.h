#pragma once
#include "actor_lod.h"
#include "close_view.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <ostream>
#include <unordered_map>
#include <vector>

namespace ef::lod::actors::detail {
using namespace il2cpp;
using camera::close_view::Bounds;

template<class T,class... Args> struct Method {
    Object info{};
    T (*fn)(Object,Args...,const void *){};
    bool bind(HMODULE game,Object method) {
        info=method;
        fn=reinterpret_cast<decltype(fn)>(entry(info,game));
        return fn!=nullptr;
    }
    T operator()(Object self,Args... args) const {return fn(self,args...,info);}
};

// Keep the original state only for properties this module changed.
struct Pair;
struct Part {
    Weak renderer{};
    Object mesh{},owner{},parent{};
    Mesh key;
    Pair *family{};
    bool muted{},enabled{},unhidden{},activated{},occlusion{},sourceActive{};
    bool wasEnabled{},wasHidden{};
    camera::close_view::Lease bounds;
    bool changed() const {return muted || enabled || unhidden || activated || occlusion || bounds.active;}
};

struct Family {
    Object owner{};
    std::string part;
    bool operator==(const Family &) const=default;
};
struct Hash {
    size_t operator()(const Family &f) const {
        return std::hash<Object>{}(f.owner)^std::hash<std::string>{}(f.part);
    }
};
struct Pair {
    Object high{};
    bool low{},ready{},ambiguous{};
};
struct Stats {
    unsigned parts{},pairs{},muted{},restoredHigh{},eyes{},missing{},ambiguous{};
    bool operator==(const Stats &) const=default;
};

struct State {
    const uid::UnityApi *api{};
    size_t cached=SIZE_MAX;
    Pin pin{};
    Object (*classType)(Object){};
    Object (*typeObject)(Object){};
    Object (*objectClass)(Object){};
    Object skinned{},rigid{},renderer{},animator{},filter{},children{},all{};
    Method<int32_t> length,childCount,shadowMode,vertexCount;
    Method<Object,int32_t> valueAt;
    Method<Object> name,gameObject,transform,parent,skinMesh,filterMesh,group,rootBone;
    Method<Object,Object,bool> ancestor;
    Method<Object,Object> component;
    Method<bool> active,activeSelf,enabled,hidden,occlusion;
    Method<void,bool> setActive,setEnabled,setHidden,setOcclusion;
    Method<void,Bounds *> getBox,setBox;
    Method<void,float *> inverse;

    // Only mutable on the game thread. Raw map keys are never dereferenced
    // until the corresponding live managed object has been resolved.
    std::unordered_map<Object,Part> parts;
    std::unordered_map<Family,Pair,Hash> families;
    std::vector<Object> order;
    std::vector<std::pair<Object,std::string_view>> faces;
    std::vector<Object> watch;
    std::vector<Object> rebound,incomplete;
    uint64_t retryAt{},nextSceneScan{};
    size_t cursor{};
    bool busy{},dirty{},pending{},discover=true;
    std::atomic<unsigned> tracked{},paired{},muted{},promoted{},eyes{},missing{},ambiguous{};
    std::atomic<uint64_t> errors{},scans{},retries{};
    Stats reported{};
    uint64_t reportedErrors{};

    bool alive(Object o) const {
        if (!o) return false;
        Object native{};
        std::memcpy(&native,static_cast<char *>(o)+cached,sizeof(native));
        return native!=nullptr;
    }
    Object managed_type(Object klass) const {return typeObject(classType(klass));}
    Object resolve(const Part &p) const {
        const auto r=api->gchandle_get_target(p.renderer);
        return alive(r)?r:nullptr;
    }
    Object shared(Object r) const {
        const auto cls=objectClass(r);
        if (cls==skinned) return skinMesh(r);
        if (cls!=rigid || !filter || !filterMesh.fn || !component.fn) return nullptr;
        const auto f=component(r,managed_type(filter));
        return alive(f)?filterMesh(f):nullptr;
    }
    std::optional<Mesh> identify_object(Object o) const {
        const auto text=name(o);
        if (!text) return {};
        const auto n=api->string_length(text);
        return n>0?identify({api->string_chars(text),size_t(n)}):std::nullopt;
    }
    void release_eye(Part &p,Object r) {
        if (p.occlusion && !occlusion(r)) setOcclusion(r,true);
        p.occlusion=false;
        if (p.bounds.active) {
            Bounds box{},original{};
            getBox(r,&box);
            if (p.bounds.restore(box,original)) setBox(r,&original);
        }
    }
    void restore(Part &p,Object r) {
        if (!r || !p.changed()) return;
        release_eye(p,r);
        if (p.muted && hidden(r)) setHidden(r,false);
        if (p.unhidden && !hidden(r)) setHidden(r,true);
        if (p.enabled && enabled(r)) setEnabled(r,false);
        if (p.activated) {
            const auto go=gameObject(r);
            if (alive(go) && activeSelf(go)) setActive(go,false);
        }
        p.muted=p.enabled=p.unhidden=p.activated=false;
    }
    void forget(Part &p) {
        restore(p,resolve(p));
        api->gchandle_free(p.renderer);
        dirty=true;
    }
    void see(Object r,Object animatorType,Object &lastGroup) {
        if (!alive(r)) return;
        const auto mesh=shared(r);
        auto old=parts.find(r);
        if (!mesh && old==parts.end()) return;
        const auto tr=transform(r);
        const auto par=alive(tr)?parent(tr):nullptr;
        if (old!=parts.end() && (resolve(old->second)!=r || old->second.mesh!=mesh || old->second.parent!=par)) {
            forget(old->second);
            parts.erase(old);
            old=parts.end();
        }
        if (!alive(mesh)) return;
        if (old==parts.end()) {
            auto key=identify_object(mesh);
            if (!key) key=identify_object(r);
            if (!key || shadowMode(r)==3 || vertexCount(mesh)<=0) return;
            auto owner=ancestor(r,animatorType,true);
            if (!alive(owner) && objectClass(r)==skinned) owner=rootBone(r);
            if (!alive(owner)) owner=par;
            if (!alive(owner)) return;
            const auto h=api->gchandle_new_weakref(r,false);
            if (!h) return;
            parts.emplace(r,Part{h,mesh,owner,par,std::move(*key)});
            dirty=true;
        }
        pending=true;
        const auto g=group(r);
        if (g && g!=lastGroup) {pin(g);lastGroup=g;}
    }

    // Find already-created skinned actors too, including pooled models and
    // those spawned outside the normal character/preview callbacks.
    void collect(Object root) {
        Object error{};
        auto type=managed_type(root?renderer:skinned);
        auto animatorType=managed_type(animator);
        if (!type || !animatorType) return;
        bool inactive=true;
        int include=1,unsorted=0;
        Object args[]{type,root?static_cast<Object>(&inactive):static_cast<Object>(&include),&unsorted};
        const auto array=api->runtime_invoke(root?children:all,root,args,&error);
        if (error || !array) {++errors;return;}
        const auto n=length(array);
        Object lastGroup{};
        for (int i=0;i<n;++i) see(valueAt(array,i),animatorType,lastGroup);
        ++scans;
    }

    // A pooled model may announce just the active lower renderer. Look
    // for inactive siblings on that actor, never on another copy of it.
    void recover() {
        std::vector<Object> visited;
        const auto type=managed_type(animator);
        for (auto r:incomplete) {
            const auto it=parts.find(r);
            if (it==parts.end() || resolve(it->second)!=r) continue;
            auto root=ancestor(r,type,true);
            if (!alive(root)) root=parent(transform(r));
            if (!alive(root) || std::find(visited.begin(),visited.end(),root)!=visited.end()) continue;
            visited.push_back(root);
            collect(root);
        }
        ++retries;
    }

    void visibility(Object r,bool isEnabled,bool value) {
        const auto it=parts.find(r);
        if (it==parts.end()) return;
        auto &p=it->second;
        // Restore the last state requested by the game when releasing.
        // Repeated writes of the same value need no family pass.
        if (isEnabled) {
            p.enabled=false;
            pending|=p.wasEnabled!=value;
        } else {
            p.muted=p.unhidden=false;
            pending|=p.wasHidden!=value;
        }
    }

    void rebuild() {
        families.clear();
        order.clear();
        watch.clear();
        cursor=0;
        for (auto &[r,p]:parts) {
            watch.push_back(r);
            auto &f=families[{p.owner,p.key.part}];
            p.family=&f;
            if (!p.key.level) {
                if (f.high) f.ambiguous=true;
                f.high=r;
                order.push_back(r);
            }
        }
        // Resolve the visible face before deciding whether its eyes belong.
        std::partition(order.begin(),order.end(),[&](Object r){return parts.at(r).key.kind!=Kind::Eye;});
        dirty=false;
    }

    // Apply the same local bounds margin as the close-view guard. Small
    // skinned eye meshes can be culled independently of a visible face.
    void eye_bounds(Part &p,Object r) {
        if (!getBox.fn || !setBox.fn || !inverse.fn) return;
        Bounds box{},padded{};
        getBox(r,&box);
        if (!p.bounds.active || !box.same_size(p.bounds.written)) {
            float matrix[16]{};
            inverse(r,matrix);
            if (p.bounds.update(box,matrix,padded)) setBox(r,&padded);
        }
        if (p.bounds.active && occlusion.fn && setOcclusion.fn && occlusion(r)) {
            setOcclusion(r,false);
            p.occlusion=true;
        }
    }

    bool promote(Part &p,Object r,bool needed) {
        auto go=gameObject(r);
        if (!alive(go) || shadowMode(r)==3) return false;
        if (!active(go)) {
            // Only a leaf on an active parent can be an isolated LOD
            // switch. Never wake a hidden character or a costume branch.
            if (!needed || activeSelf(go)) return false;
            const auto tr=transform(r);
            if (!tr || childCount(tr)!=0) return false;
            const auto par=parent(tr);
            if (!alive(par) || !active(gameObject(par))) return false;
            setActive(go,true);
            p.activated=true;
            if (!active(go)) return false;
        }
        if (needed && !enabled(r)) {setEnabled(r,true);p.enabled=true;}
        if (needed && hidden(r)) {setHidden(r,false);p.unhidden=true;}
        return enabled(r) && !hidden(r);
    }

    // Catch pooling, reparenting and native visibility changes that did
    // not pass through a managed setter. Fixed work on unchanged frames.
    bool changed() {
        if (dirty || pending) return true;
        for (size_t i=0;i<std::min<size_t>(4,watch.size());++i) {
            if (cursor==watch.size()) cursor=0;
            auto &p=parts.at(watch[cursor++]);
            const auto r=resolve(p);
            if (!r || shared(r)!=p.mesh || parent(transform(r))!=p.parent) return true;
            if (p.key.level && p.sourceActive!=(active(gameObject(r)) && enabled(r) &&
                (p.muted || !hidden(r)) && shadowMode(r)!=3)) return true;
            if ((p.muted && !hidden(r)) || (p.family->ready && !p.key.level &&
                (!active(gameObject(r)) || !enabled(r) || hidden(r)))) return true;
            if (!p.family->ready && !p.key.level && !p.family->ambiguous &&
                active(gameObject(r)) && enabled(r) && !hidden(r) && shadowMode(r)!=3) return true;
        }
        return false;
    }
    void enforce() {
        Stats stats;
        pending=false;
        for (auto &[_,f]:families) f.low=f.ready=false;
        // Validate the mesh before keeping a decision across a pooled
        // renderer swap. Never pair different actors by name alone.
        rebound.clear();
        for (auto it=parts.begin();it!=parts.end();) {
            auto &p=it->second;
            const auto r=resolve(p);
            if (!r || shared(r)!=p.mesh || parent(transform(r))!=p.parent) {
                forget(p);
                it=parts.erase(it);
                if (r) rebound.push_back(r);
            } else ++it;
        }
        Object lastGroup{};
        for (auto r:rebound) see(r,managed_type(animator),lastGroup);
        if (dirty) rebuild();
        for (auto &[r,p]:parts) {
            if (!p.key.level) continue;
            // Our own mask must not make the source disappear on the next check.
            p.sourceActive=active(gameObject(r)) && enabled(r) && (p.muted || !hidden(r)) && shadowMode(r)!=3;
            p.family->low|=p.sourceActive;
        }
        faces.clear();
        for (auto r:order) {
            auto &p=parts.at(r);
            auto &f=*p.family;
            if (f.ambiguous) {restore(p,r);continue;}
            const bool eye=p.key.kind==Kind::Eye;
            const bool face=eye && std::find(faces.begin(),faces.end(),std::pair{p.owner,p.key.actor()})!=faces.end();
            if (!f.low && !face && p.changed()) restore(p,r);
            f.ready=promote(p,r,f.low || face);
            if (f.ready && p.key.kind==Kind::Face) faces.emplace_back(p.owner,p.key.actor());
            if (face && f.ready) {eye_bounds(p,r);++stats.eyes;}
            else if (eye) release_eye(p,r);
            if (p.enabled || p.activated || p.unhidden) ++stats.restoredHigh;
        }
        incomplete.clear();
        for (auto &[r,p]:parts) {
            if (!p.key.level) continue;
            // Gate only the paired lower renderer. Keep unresolved geometry
            // until the high mesh has really arrived and is usable.
            if (!p.family->ready || shadowMode(r)==3) {
                if (p.sourceActive && !p.family->high) incomplete.push_back(r);
                restore(p,r);
                continue;
            }
            if (!hidden(r)) {setHidden(r,true);p.muted=true;}
            if (p.muted) ++stats.muted;
        }
        for (auto &[r,p]:parts) {
            p.wasEnabled=enabled(r);
            p.wasHidden=hidden(r);
        }
        for (const auto &[_,f]:families) {
            stats.pairs+=f.ready && f.low;
            stats.missing+=f.low && !f.ready;
            stats.ambiguous+=f.ambiguous;
        }
        tracked=unsigned(parts.size());paired=stats.pairs;muted=stats.muted;
        promoted=stats.restoredHigh;eyes=stats.eyes;missing=stats.missing;ambiguous=stats.ambiguous;
    }
    void clear() {
        for (auto &[_,p]:parts) forget(p);
        parts.clear();families.clear();order.clear();faces.clear();watch.clear();incomplete.clear();
        retryAt=nextSceneScan=0;
        tracked=0;paired=0;muted=0;promoted=0;eyes=0;missing=0;ambiguous=0;
        discover=true;
        pending=dirty=false;
    }
};
} // namespace ef::lod::actors::detail
