#pragma once
#include "camera_math.h"
#include <cstring>
#include <optional>

// Engine-free part of the node offsets.
namespace ef::nodes {
using camera::Quat;
using camera::Vec3;
struct LocalPose {
    Vec3 position{};
    Quat rotation{0,0,0,1};
    // Exact: the engine stores what it is given and returns it unchanged,
    // so any other bits come from the game.
    bool operator==(const LocalPose &o) const {return !std::memcmp(this,&o,sizeof(o));}
};
static_assert(sizeof(LocalPose)==28);
struct Shift {
    Vec3 offset{};
    Quat turn{0,0,0,1};  // in the parent's axes
    Quat after{0,0,0,1}; // in the node's own
    bool operator==(const Shift &o) const {return !std::memcmp(this,&o,sizeof(o));}
};

// The local pose of one node with a shift laid over the game's own. The
// game writes some nodes in every frame and others once. Either way, a pose
// that is not the last one written here is the game's new original.
class Lease {
    bool held{},shifted{};
    LocalPose original{},written{};
    Shift applied{};
public:
    // The pose to write, if the node needs one.
    std::optional<LocalPose> apply(const LocalPose &now,const Shift &shift) {
        const bool ours=held && now==written;
        if (ours && shift==applied) return {};
        if (!ours) original=now;
        held=true;
        applied=shift;
        written=now;
        if (shift==Shift{}) {
            // Neutral values hand back what an earlier shift replaced.
            const bool restore=ours && shifted;
            shifted=false;
            return restore?std::optional(original):std::nullopt;
        }
        shifted=true;
        return LocalPose{original.position+shift.offset,camera::normalize(shift.turn*original.rotation*shift.after)};
    }
    // What the engine reads back after a write.
    void wrote(const LocalPose &now) {written=now;}
    // The pose to write when the rule ends. A pose the game wrote since stays.
    std::optional<LocalPose> release(const LocalPose &now) const {
        return held && shifted && now==written?std::optional(original):std::nullopt;
    }
};
}
