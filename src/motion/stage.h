#pragma once
#include "retarget.h"

namespace ef::motion {
// Where a performance takes place: the character's root when it started.
struct Place {
    Vec3 position{};
    Quat rotation{0,0,0,1};
};
// Where the user put the whole stage or one dancer: metres to the right, up
// and forward as the leading dancer faces, and degrees to the right.
struct Spot {
    float x{},y{},z{},turn{};
    bool operator==(const Spot &) const=default;
};
inline constexpr float spotRange=5,spotHeight=2;
inline Spot within(Spot s) {
    const auto keep=[](float v,float most) {return std::isfinite(v)?std::clamp(v,-most,most):0.f;};
    return {keep(s.x,spotRange),keep(s.y,spotHeight),keep(s.z,spotRange),std::isfinite(s.turn)?camera::wrap(s.turn):0.f};
}
inline Place moved(const Place &p,const Spot &s) {
    return {p.position+camera::rotate(p.rotation,{s.x,s.y,s.z}),camera::normalize(p.rotation*camera::euler(0,s.turn,0))};
}
// A dancer goes along when the stage moves, and steps aside on the moved one.
inline Place moved(const Place &p,const Place &stage,const Place &after,const Spot &own) {
    const Quat back{-stage.rotation.x,-stage.rotation.y,-stage.rotation.z,stage.rotation.w};
    const auto at=camera::rotate(back,p.position-stage.position)+Vec3{own.x,own.y,own.z};
    return {after.position+camera::rotate(after.rotation,at),
            camera::normalize(after.rotation*back*p.rotation*camera::euler(0,own.turn,0))};
}
// Moves a place towards another one, quickly but not at once: cloth and the
// pictures of a moment ago cannot follow a jump.
inline void approach(Place &now,const Place &goal,float seconds,float speed=12,float turning=540) {
    const auto way=goal.position-now.position;
    const float left=std::sqrt(camera::dot(way,way)),step=speed*seconds;
    now.position=left<=step?goal.position:now.position+way*(step/left);
    const float angle=2*std::acos(std::clamp(std::abs(camera::dot(now.rotation,goal.rotation)),0.f,1.f))*180/camera::pi;
    now.rotation=angle<=turning*seconds?goal.rotation:camera::slerp(now.rotation,goal.rotation,turning*seconds/angle);
}
// The camera of a motion in the game's world. It looks along its own +Z at
// a target point from a distance, which files store as a negative number.
struct View {
    // Metres per MMD unit across the stage, upwards, and along the view.
    // The last two follow the height of the character.
    float across=.08f,up=.08f,along=.08f;
    float lift{},widen{}; // metres and degrees on top
};
inline camera::Pose to_world(const CameraSample &s,const Place &place,const View &v) {
    constexpr float degrees=180/camera::pi;
    const auto turn=camera::euler(-s.angles.x*degrees,-s.angles.y*degrees,-s.angles.z*degrees);
    const Vec3 target{s.target.x*v.across,s.target.y*v.up+v.lift,s.target.z*v.across};
    // Half a turn about the vertical takes the view to the game's axes.
    constexpr Quat half{0,1,0,0};
    const auto local=to_game(target+camera::rotate(turn,{0,0,s.distance*v.along}));
    return {place.position+camera::rotate(place.rotation,local),camera::normalize(place.rotation*half*turn),
            std::clamp(s.fov+v.widen,camera::minFov,camera::maxFov)};
}
}
