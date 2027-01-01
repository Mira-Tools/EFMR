#pragma once
#include "skeleton.h"
#include "game/camera_math.h"

// Bones that no component of the game supplies. Each one carries a prop and
// moves with one bone of the body at a time, at a place that changes with
// time. Changing hands is the start of the next grip.
namespace ef::rig {
struct PropTrack {
    // From its start on, the prop moves with this bone of the palette.
    struct Grip {
        double start{};
        u32 bone{};
        // The bone's bind pose in the space of the mesh. The identity for
        // keys that are in that space themselves.
        camera::Vec3 position{};
        camera::Quat rotation{0,0,0,1};
        size_t first{},end{}; // its keys
    };
    struct Key {double time{};camera::Vec3 position{};camera::Quat rotation{0,0,0,1};};
    std::vector<Grip> grips;
    std::vector<Key> keys;
    // Gives each grip the keys of its time. False when one has none or the
    // times do not ascend.
    bool settle();
    // Where the bone's matrix takes the prop's own vertices from, as three
    // rows of four.
    struct Pose {
        u32 bone=UINT32_MAX;
        std::array<float,12> matrix{};
        bool operator==(const Pose &) const=default;
    };
    // Keys blend within a grip only. A blend across a change of hands would
    // send the prop through the air.
    Pose at(double time,float scale=1) const;
};
struct PropBone {u32 bone{};PropTrack::Pose now,before;};
// Completes the rows of props whose bone the component just supplied. The
// current rows take the pose of this frame and the history that of the one
// before. Returns the end of the rows written, or 0.
size_t pose_props(std::span<const PropBone> props,const Component &part,std::span<unsigned char> palette,
                  u32 firstRow,u32 poseRows,u32 poses);
}
