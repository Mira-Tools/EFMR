#pragma once
#include "retarget.h"
#include <array>
#include <limits>

// Hands that hold on to something while the body dances: a partner's hand, a
// prop, the dancer's own hip. Engine-free, in root space as retarget.h.
namespace ef::motion {
struct Contact {
    std::string name;      // of its section, for the log
    int dancer=1;          // whose hand, counted from 1
    bool left{};
    // Where to: a bone of this dancer (0 is the same one), or the stage.
    int other{};
    bool stage{};
    std::string bone;
    Vec3 offset{};         // metres, in the axes of the bone or of the stage
    Quat turn{0,0,0,1};    // of the hand in the same axes, if `turns`
    bool turns{};
    double from{},until=std::numeric_limits<double>::infinity(); // seconds
    float in=.3f,out=.3f;  // how long it takes to get there and back
    float weight=1;
    // How much it counts at a time of the motion, eased at both ends.
    float strength(double time) const;
};

// The pose of a whole skeleton in root space, from the poses of its bones
// against their parents.
class Figure {
    std::vector<int> parents;
    std::vector<Transform> rest;
public:
    std::vector<Transform> local;
    std::vector<Vec3> position;
    std::vector<Quat> rotation;
    Figure()=default;
    explicit Figure(std::span<const GameBone> bind);
    bool empty() const {return rest.empty();}
    // Every bone rests on its parent as in the bind pose.
    void begin() {local=rest;}
    void settle(size_t from=0);
    // Turns a bone in root space. What hangs from it follows with settle.
    void turn(int bone,Quat to);
};

// Keeps the twist bones of the arms between their neighbours when something
// turns these after the motion did. Any pose will do that had them right.
class Twists {
    struct Part : TwistBone {Quat rest{0,0,0,1};float before{};};
    std::vector<Part> parts;
public:
    Twists()=default;
    explicit Twists(std::span<const GameBone> bind);
    void note(const Figure &figure);
    // Both figures settled. Settle again before the twist bones are read.
    void follow(Figure &figure) const;
};

class Arms {
    struct Arm {
        int base=-1,upper=-1,fore=-1,hand=-1;
        Vec3 pole{};       // where the elbow points, in the axes of the base
    };
    std::array<Arm,2> arms; // left and right
public:
    struct Goal {Vec3 at{};Quat hand{0,0,0,1};float weight{};bool turns{};};
    Arms()=default;
    explicit Arms(std::span<const GameBone> bind);
    bool has(bool left) const {return arms[left?0:1].hand>=0;}
    // Moves one hand towards its goals, which share it by weight. The arm is
    // never stretched: out of reach it points at the goal. Returns how many
    // metres are missing. `settle` carries the body along afterwards.
    float reach(Figure &figure,bool left,std::span<const Goal> goals);
};
}
