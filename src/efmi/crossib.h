#pragma once
#include <array>
#include <cstdint>

namespace ef {
// Families with a known DXBC declaration and an unambiguous skinned
// Vulkan interface. A family selects a scalar filter, never a command.
enum class CrossIBVertex : std::uint8_t {
    None, Pose, Prepass, CompactPrepass, Material, WideMaterial, Outline,
    PairedPose, PairedPrepass, PairedMaterial, TexturedPrepass, PairedWideMaterial, PairedOutline, Count
};
struct CrossIBFilters {
    std::array<std::uint8_t,static_cast<unsigned>(CrossIBVertex::Count)> values{};
    void add(CrossIBVertex layout,std::uint8_t filter) {
        auto &v=values[static_cast<unsigned>(layout)];
        if (!v) v=filter;
        else if (v!=filter) v=1; // An ambiguous family stays disabled.
    }
    unsigned get(CrossIBVertex layout,bool embedded=false) const {
        const auto index=static_cast<unsigned>(layout);
        if (index>=values.size()) return 0;
        const auto value=values[index];
        if (value || !embedded) return value>1?value:0;
        using enum CrossIBVertex;
        switch (layout) {
        case Pose:case PairedPose:return 200;
        case Prepass:case CompactPrepass:case PairedPrepass:case TexturedPrepass:return 201;
        case Material:case WideMaterial:case PairedMaterial:case PairedWideMaterial:return 202;
        case Outline:case PairedOutline:return 203;
        default:return 0;
        }
    }
};
}
