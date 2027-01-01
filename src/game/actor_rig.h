#pragma once
#include "engine_link.h"
#include "motion/retarget.h"
#include <array>
#include <string>
#include <unordered_set>
#include <vector>

// The live skeleton of a character: its transforms by name, their bind
// pose, and what belongs to it. Main thread only.
namespace ef::actor {
using il2cpp::Object;
using il2cpp::Weak;
using motion::Quat;
using motion::Vec3;

struct Rig {
    // Strong handles keep the managed objects, not the character: Unity
    // clears m_CachedPtr when it destroys one.
    std::vector<Weak> handles;
    Object entity{},animation{},animator{},root{},solver{},movement{};
    std::vector<Object> bones;            // parallel to bind
    std::vector<motion::GameBone> bind;   // bind[0] is the root itself
    float size=1;                         // the root's scale, not part of bind
    struct Renderer {Object object{};std::array<float,6> game{},ours{};bool grown{};float reach{};};
    std::vector<Renderer> renderers;
    bool empty() const {return bones.empty();}
};

class Engine {
    friend struct Fake; // tests/dance_cast.cpp
    engine::Call<Object()> player,mainCharacter;
    engine::Call<bool(Object)> squadLoading,released,moving,inAir,climbing,active;
    engine::Call<int32_t(Object)> slotCount,childCount;
    engine::Call<Object(Object,int32_t)> member,child;
    engine::Call<Object(Object)> animation,movement,transform,gameObject,parent,name,smrBones,sharedMesh,bindposes;
    engine::Call<Object(Object,Object,bool)> componentIn,componentsIn;
    engine::Call<void(Object,Vec3 *,Quat *)> getPose,getLocal;
    engine::Call<void(Object,Vec3,Quat)> setLocal;
    engine::Call<void(Object,float *)> scale,getBounds,setBounds;
    Object solverType{},skinType{},animatorType{};
    size_t squad=SIZE_MAX,animatorAt=SIZE_MAX;
    bool take(const engine::Live &live,Rig &out,std::string &problem,bool hanging,const std::unordered_set<std::string> *also,bool below) const;
public:
    void bind(engine::Binder &b);
    Object main() const {return mainCharacter();}
    // The squad by slot, null for an empty one. False while it loads.
    bool members(const engine::Live &live,std::array<Object,4> &out) const;
    // False for an entity without a usable model, with the reason. `hanging`
    // adds what hangs from the hips to the bones of the body, and `also`
    // further bones by their plain names.
    bool capture(const engine::Live &live,Object entity,Rig &out,std::string &problem,bool hanging=false,
                 const std::unordered_set<std::string> *also=nullptr) const;
    // The same for a model that no entity owns. `below` adds what hangs
    // directly from the further bones.
    bool capture_model(const engine::Live &live,Object animator,Rig &out,std::string &problem,bool hanging=false,
                       const std::unordered_set<std::string> *also=nullptr,bool below=false) const;
    Object model(const Rig &rig) const {return gameObject(rig.animator);}
    // The animator of a character, and the first one in an object.
    Object animator_of(Object entity) const;
    Object animator_in(Object object) const {return componentIn(object,animatorType,true);}
    Object root_of(Object animator) const {return transform(animator);}
    // The model that an animator belongs to is an instance of this prefab.
    bool instance_of(const engine::Live &live,Object root,std::string_view prefab) const;
    // The object that carries the prefab's name, or the animated one.
    std::string prefab_of(const engine::Live &live,Object root) const;
    // One bone of a character by its plain name, the model's root without
    // one. Null when the character shows another prefab than the named one.
    Object find(const engine::Live &live,Object entity,std::string_view prefab,std::string_view bone) const;
    void release(const engine::Live &live,Rig &rig) const;
    // The model still is this character's. Shown is asked separately, as a
    // hidden one can still be handed back.
    bool exists(const engine::Live &live,const Rig &rig) const;
    bool shown(const Rig &rig) const {return active(gameObject(rig.animator));}
    bool walking(const Rig &rig) const;
    motion::Transform pose(Object transform) const {
        motion::Transform t;
        getPose(transform,&t.position,&t.rotation);
        return t;
    }
    motion::Transform local(Object transform) const {
        motion::Transform t;
        getLocal(transform,&t.position,&t.rotation);
        return t;
    }
    void place(Object transform,const motion::Transform &t) const {setLocal(transform,t.position,t.rotation);}
    // Room for a body that leaves the place its entity stands on, so the
    // game does not cull it, `reach` metres away. Restored only where nothing
    // else changed it.
    void grow(const engine::Live &live,Rig &rig,bool grown,float reach=0) const;
};
}
