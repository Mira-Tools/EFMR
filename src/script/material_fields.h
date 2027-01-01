#pragma once
#include <array>
#include <string_view>

namespace ef::script {
// Names and defaults shared by the compiler, staged reads and application.
inline constexpr std::string_view colorFields[]={"hue","saturation","value","intensity","mix"};
inline constexpr std::array<float,5> colorDefaults{0,0,0,1,1};
inline constexpr std::string_view baseFields[]={"diffuse","lightmap","normal"};
inline constexpr std::string_view materialPrefix="material.";
inline constexpr std::string_view activePrefix="active.";
// These values are already converted to the units used by the shader.
// A local override must retain the other channels without reapplying mix.
enum AppliedField { HueTurns, SaturationOffset, ValueOffset, Intensity, EffectsEnabled, TexturesEnabled, AppliedCount };
inline constexpr std::string_view appliedFields[]={
    "hue_turns","saturation_offset","value_offset","intensity","effects_enabled","textures_enabled"
};
inline int applied_index(std::string_view field) {
    for (unsigned i=0;i<AppliedCount;++i) if (field==appliedFields[i]) return int(i);
    return -1;
}

inline int parameter_index(std::string_view field) {
    for (unsigned i=0;i<std::size(colorFields);++i) if (field==colorFields[i]) return int(i);
    return -1;
}
inline int base_index(std::string_view field) {
    for (unsigned i=0;i<std::size(baseFields);++i) if (field==baseFields[i]) return int(i);
    return -1;
}
// What a coordinate transform acts on, in the order of DrawEdits::rows.
inline constexpr std::string_view movedFields[]={"uv","diffuse.uv","lightmap.uv","normal.uv","glow.uv","cutout.uv"};
inline int moved_index(std::string_view key) {
    if (!key.starts_with(materialPrefix)) return -1;
    key.remove_prefix(materialPrefix.size());
    for (unsigned i=0;i<std::size(movedFields);++i) if (key==movedFields[i]) return int(i);
    return -1;
}
inline bool texture_field(std::string_view field) {
    if (field.starts_with(activePrefix)) field.remove_prefix(activePrefix.size());
    return base_index(field)>=0 || field=="glow" || field=="cutout" || field=="rain" || field=="discard";
}
}
