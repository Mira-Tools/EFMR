#pragma once
#include "engine_link.h"
#include "motion/vmd.h"
#include <optional>

// What a dancer stands on at a place the game did not put it. Main thread only.
namespace ef::ground {
using motion::Vec3;
class Reader {
    friend struct Fake; // tests/dance_cast.cpp
    // UnityEngine.RaycastHit of this engine, as the export of the game has it.
    struct Hit {Vec3 point{},normal{};uint32_t face{};float distance{},uv[2]{};int32_t collider{},index{},ecs[2]{};void *actor{};};
    static_assert(sizeof(Hit)==64);
    engine::Call<bool(Vec3,Vec3,Hit *,float,int32_t,int32_t)> cast;
    il2cpp::Object mask{};
    std::string missing;
public:
    // Nothing here is needed by the rest of the runtime. What is missing is
    // named by `lacks`.
    void bind(engine::Binder &b);
    const std::string &lacks() const {return missing;}
    // The height of the scenery within a step above and a storey below a
    // point. Characters and triggers do not count.
    std::optional<float> below(const engine::Live &live,Vec3 at) const;
};
}
