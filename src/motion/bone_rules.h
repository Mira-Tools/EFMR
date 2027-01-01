#pragma once
#include "retarget.h"
#include "game/node_pose.h"
#include <array>
#include <functional>

// Bones that give way to other bones, such as a shoulder pad that lifts with
// the arm. A rule reads how far its source turned from the bind pose and adds
// a turn to its target. Engine-free, on rotations against the parent.
namespace ef::motion {
struct BoneRule {
    std::string source,target;
    // The turn about the axis, or how far the bone tilted about it. A tilt
    // leaves out the turn about the bone's own length.
    enum Measure : uint8_t {Twist,Swing} measure{};
    Vec3 axis{1,0,0};          // a unit vector in the axes of the source
    Vec3 along{};              // the source's length. Zero: towards its farthest child
    Vec3 turn{1,0,0};          // of the added turn, in the axes of the target
    // Degrees read to degrees added, ascending, flat beyond both ends.
    std::vector<std::array<float,2>> curve;
    bool operator==(const BoneRule &o) const;
    float added(float degrees) const;
};
// In degrees, against the bind rotation. Both rotations are relative to the
// parent. `along` is a unit vector and only matters for a swing.
float measured(const BoneRule &rule,Quat bind,Quat now,Vec3 along);

// The order in which rules can run: one that moves a bone before those that
// read it, otherwise as given. Each entry names the bone it reads and the
// bone it turns. Rules that feed each other in a circle have no such order.
struct RuleOrder {std::vector<size_t> order,looped;};
RuleOrder order_rules(std::span<const std::array<std::string,2>> bones);

// The rules of one model on its bones.
class RuleRig {
public:
    // One engine transform, read and written against its parent. The poses of
    // bones that another module writes are in its buffer instead.
    struct Ops {
        std::function<Transform(void *bone)> read;
        std::function<void(void *bone,const Transform &pose)> write;
    };
    struct Value {float strength{};bool active{};};
    // Binds one more rule, in running order. False with the reason when the
    // skeleton does not fit. `bones` are the transforms of `bind`.
    bool add(size_t index,const BoneRule &rule,std::span<const GameBone> bind,std::span<void *const> bones,std::string &why);
    size_t size() const {return bound.size();}
    // Nothing is active and nothing is turned.
    bool idle(std::span<const Value> values) const;
    // `bones` and `poses` name the bones that the caller writes itself.
    void run(std::span<const Value> values,const Ops &ops,std::span<void *const> bones={},std::span<Transform> poses={});
    // Hands every bone back, unless the game wrote another pose since.
    void release(const Ops &ops);
private:
    struct Node {
        void *bone{};
        bool target{};
        int slot=-1;          // in the caller's buffer
        nodes::Lease lease;
        Quat extra{0,0,0,1};
        Transform pose;
        bool settled{};
    };
    struct Bound {size_t index{};BoneRule rule;size_t source{},target{};Quat bind{0,0,0,1};Vec3 along{1,0,0};};
    std::vector<Node> nodes;
    std::vector<Bound> bound;
    std::vector<void *> mapped;
    bool turned{};
    size_t node(void *bone,bool target);
    const Transform &settle(Node &n,const Ops &ops,std::span<Transform> poses);
};
}
