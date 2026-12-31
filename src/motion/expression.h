#pragma once
#include "vmd.h"

// The face of a motion, carried over to a character of the game. Motions
// name expressions of the model they were made for. The game poses a face by
// bones, through controls whose names differ from character to character.
// Engine-free.
namespace ef::motion {
// One bone as the game keeps it, or what a control adds to it: rotations are
// angles in degrees, which add up before they become a rotation.
struct FaceBone {Vec3 position{},rotation{},scale{};};
struct FaceShare {int bone{};FaceBone delta;};
struct FaceControl {std::string name;std::vector<FaceShare> bones;};
Quat face_rotation(Vec3 degrees);
// Far moves put a bone out of sight, for parts the face swaps.
inline bool hides(const FaceBone &delta) {
    const auto away=[](float v) {return std::abs(v)>1;};
    return away(delta.position.x) || away(delta.position.y) || away(delta.position.z);
}
// The face with every control at its weight. `share` tells how much of a
// bone is ours: the game's own expression keeps the rest, so controls can
// come and go without a jump. Bones without a share are the game's.
void compose(const std::vector<FaceControl> &controls,std::span<const float> weights,std::span<const FaceBone> base,
             std::span<const FaceBone> game,std::vector<FaceBone> &out,std::vector<float> &share);

// Whether a file moves a face at all. Many hold one key of zero for every
// expression of their model.
bool expressive(const Vmd &face);

// Binds the expressions of one motion to the controls of one character.
// Keep the motion alive.
class Expression {
    enum Group : uint8_t {Free,Lips,LeftLids,RightLids,GroupCount};
    struct Target {size_t control{};float factor{};};
    struct Drive {const Track<MorphKey> *track{};std::vector<Target> to;};
    struct Gaze {const Track<BoneKey> *both{},*own{};int control[4]{-1,-1,-1,-1};}; // up, down, left, right
    std::vector<Drive> drives;
    std::vector<Group> groups; // per control
    Gaze gaze[2];              // left, right
public:
    // `body` turns the eyes where the file with the expressions does not.
    Expression(const Vmd &face,const Vmd &body,const std::vector<FaceControl> &controls);
    std::vector<std::string> matched,unmatched;
    // The motion closes the eyes itself, so the game must not blink.
    bool blinks{};
    bool empty() const {return matched.empty();}
    // A weight from 0 to 1 per control.
    void evaluate(double frame,std::vector<float> &weights) const;
};
// Names for the log, cut to a length with the number left out.
std::string listed(const std::vector<std::string> &names,size_t limit);
}
