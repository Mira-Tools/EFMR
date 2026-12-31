#pragma once
#include "retarget.h"

namespace ef::motion {
// Where a performance takes place: the character's root when it started.
struct Place {
    Vec3 position{};
    Quat rotation{0,0,0,1};
};
// The camera of a motion in the game's world. It looks along its own +Z at
// a target point from a distance, which files store as a negative number.
// `scale` is metres per MMD unit and `lift` raises the target by metres.
inline camera::Pose to_world(const CameraSample &s,const Place &place,float scale,float lift=0) {
    constexpr float degrees=180/camera::pi;
    const auto turn=camera::euler(-s.angles.x*degrees,-s.angles.y*degrees,-s.angles.z*degrees);
    const auto eye=s.target+camera::rotate(turn,{0,0,s.distance});
    // Half a turn about the vertical takes the view to the game's axes.
    constexpr Quat half{0,1,0,0};
    const auto local=to_game(eye)*scale+Vec3{0,lift,0};
    return {place.position+camera::rotate(place.rotation,local),camera::normalize(place.rotation*half*turn),
            std::clamp(s.fov,camera::minFov,camera::maxFov)};
}
}
