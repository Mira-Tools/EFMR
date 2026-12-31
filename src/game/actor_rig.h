#pragma once
#include "bind.h"
#include "motion/retarget.h"
#include <array>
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
    struct Renderer {Object object{};std::array<float,6> game{},ours{};bool grown{};};
    std::vector<Renderer> renderers;
    bool empty() const {return bones.empty();}
};

class Engine {
    il2cpp::Method<Object()> player,mainCharacter;
    il2cpp::Method<bool(Object)> squadLoading,released,moving,inAir,climbing,active;
    il2cpp::Method<int32_t(Object)> slotCount,childCount;
    il2cpp::Method<Object(Object,int32_t)> member,child;
    il2cpp::Method<Object(Object)> animation,movement,transform,gameObject,name,smrBones,sharedMesh,bindposes;
    il2cpp::Method<Object(Object,Object,bool)> componentIn,componentsIn;
    il2cpp::Method<void(Object,Vec3 *,Quat *)> getPose,getLocal;
    il2cpp::Method<void(Object,Vec3,Quat)> setLocal;
    il2cpp::Method<void(Object,float *)> scale,getBounds,setBounds;
    Object solverType{},skinType{};
    size_t squad=SIZE_MAX,animatorAt=SIZE_MAX;
    std::string text(const il2cpp::Binder &b,Object string) const;
public:
    void bind(il2cpp::Binder &b);
    Object main() const {return mainCharacter();}
    // The squad by slot, null for an empty one. False while it loads.
    bool members(const il2cpp::Binder &b,std::array<Object,4> &out) const;
    // Null for an entity without a usable model, with the reason.
    bool capture(const il2cpp::Binder &b,Object entity,Rig &out,std::string &problem) const;
    void release(const il2cpp::Binder &b,Rig &rig) const;
    // The model still is this character's. Shown is asked separately, as a
    // hidden one can still be handed back.
    bool exists(const il2cpp::Binder &b,const Rig &rig) const;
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
    // game does not cull it. Restored only where nothing else changed it.
    void grow(const il2cpp::Binder &b,Rig &rig,bool grown) const;
};
}
