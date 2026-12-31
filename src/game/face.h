#pragma once
#include "engine_link.h"
#include "motion/expression.h"
#include <optional>

// The live face of a character: its controls and the bones they pose, and
// what the expressions of a motion write into them. Main thread only.
namespace ef::face {
using il2cpp::Object;
using il2cpp::Weak;

struct Rig {
    std::vector<Weak> handles;
    Object component{},core{};
    struct Bone {
        Object transform{};
        int index{};     // among the game's face bones
        int slot=-1;     // in the animator's buffer, if it takes the face
        bool scaled{};   // a control changes its size
        bool valid{};    // holds what this module wrote
        motion::FaceBone game,written;
    };
    std::vector<Bone> bones;
    std::vector<motion::FaceBone> base,game,want; // parallel to bones
    std::vector<motion::FaceControl> controls;    // those with bones
    std::vector<float> weights,share;
    std::optional<motion::Expression> expression;
    bool blinkHeld{},blinkPaused{};               // paused by us, by the game before
    bool empty() const {return !core;}
};

class Engine {
    engine::Call<Object(Object)> morphs;
    engine::Call<void(Object)> complete;
    engine::Call<bool(Object)> inited;
    engine::Call<int32_t(Object,int32_t)> boneIndex;
    engine::Call<int32_t(Object)> hash;
    engine::Call<void(Object,bool,bool)> pauseBlink;
    engine::Call<void(Object,camera::Vec3 *,camera::Quat *)> getLocal;
    engine::Call<void(Object,camera::Vec3,camera::Quat)> setLocal;
    engine::Call<void(Object,float *)> getScale,setScale;
    size_t coreAt{},dataAt{},transformsAt{},poseAt{},blinkAt{},bufferAt{};
    size_t baseAt{},mappingsAt{},namesAt{},mappingHashAt{},mappingBonesAt{};
    size_t boneHashAt{},boneIdAt{},positionAt{},rotationAt{},scaleAt{};
    size_t countAt{},indicesAt{},positionsAt{},rotationsAt{},scalesAt{};
    std::string missing;
    bool current(const Rig &rig) const;
    void put(const engine::Live &live,Rig &rig,size_t bone,const motion::FaceBone &value,bool buffer) const;
public:
    Object updateInfo{}; // SkeletalMorphCore.Update(float)
    // Nothing here is needed by the rest of the runtime. What is missing
    // switches faces off and is named by `lacks`.
    void bind(engine::Binder &b);
    const std::string &lacks() const {return missing;}
    // The face of an entity for the expressions of a motion. False without
    // a control to move, with a line for the log in either case.
    bool capture(const engine::Live &live,Object entity,const motion::Vmd &face,const motion::Vmd &body,Rig &out,std::string &note) const;
    void release(const engine::Live &live,Rig &rig) const;
    // Before the game's own update of this face. It lets go of its pause of
    // the blinking every frame.
    void hold_blink(Rig &rig) const;
    // After it. The weight fades the whole performance.
    void write(const engine::Live &live,Rig &rig,double frame,float weight) const;
    // Hands back what nothing else wrote since. Only while the character
    // exists.
    void restore(const engine::Live &live,Rig &rig) const;
};
}
