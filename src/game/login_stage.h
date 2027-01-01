#pragma once
#include "motion/vmd.h"
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What the understudy of the title screen decides. Engine-free.
namespace ef::login {
using camera::Quat;
using camera::Vec3;

// A motion of the game as its controller lists it.
struct Clip {
    std::string name;
    float length{}; // seconds
    bool loops{};
    bool human{};   // made for an avatar, which the models do not have
};
// The clip to stand and wait with, or -1. The names say what a clip shows:
// it has to be an idle motion of the whole body, on both feet and without an
// enemy in sight.
int standing(std::span<const Clip> clips);
// The clip of this name without regard to case, or -1.
int named(std::span<const Clip> clips,std::string_view name);

// What tells a pose from the one a model is built in.
struct Limbs {
    std::vector<Quat> turns;  // of the upper arms and thighs, in their parents
    bool arms{};              // whether the following are known
    std::array<Vec3,2> shoulder{},hand{};
};
// A motion that reaches the model turns its limbs. Arms stretched out to both
// sides are the built pose even if something else moved.
bool posed(const Limbs &built,const Limbs &now);

// Where the actor of the scene is, in the world. Sides are left and right.
struct Body {
    Vec3 root{};
    float yaw{};
    std::optional<Vec3> pelvis;
    std::array<std::optional<Vec3>,2> thigh,foot,toe;
};
struct Spot {Vec3 at{};float yaw{};};
// Where somebody stands who takes the place of this body: on the ground at
// its feet, also while it sits, and facing the way its hips do.
Spot place_of(const Body &body);

// Goes where the actor goes, but does not sway with every breath and step.
class Follower {
    bool started{},moving{},turning{};
    Spot mean,now;
public:
    void reset() {*this={};}
    motion::Transform step(const Spot &spot,float seconds);
};
}
