#include "ground.h"
#include <cmath>

namespace ef::ground {
using namespace il2cpp;
namespace {
constexpr float above=1.5f,reach=6;
// Steeper than this is a wall, not a floor.
constexpr float level=.5f;
constexpr int32_t ignoreTriggers=1; // QueryTriggerInteraction.Ignore
}
void Reader::bind(engine::Binder &b) {
    missing.clear();
    const auto needed=b.missing;
    b.missing=&missing;
    b.call(cast,b.type("UnityEngine","Physics"),"Raycast",Boolean,{{ValueType},{ValueType},{ValueType},{Float},{Int32},integer},true);
    mask=b.statics(b.type("Beyond.Gameplay","LayerDef"),"ALL_STATIC_SCENE_WITH_TERRAIN_LAYER_MASK");
    b.missing=needed;
}
std::optional<float> Reader::below(const engine::Live &live,Vec3 at) const {
    if (!missing.empty()) return {};
    int64_t layers{};
    live.fields.field_static_get_value(mask,&layers);
    Hit hit;
    if (!int32_t(layers) || !cast({at.x,at.y+above,at.z},{0,-1,0},&hit,reach,int32_t(layers),ignoreTriggers)) return {};
    if (!(hit.normal.y>=level) || !std::isfinite(hit.point.y)) return {};
    return hit.point.y;
}
}
