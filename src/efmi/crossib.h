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
    unsigned get(CrossIBVertex layout) const {
        const auto index=static_cast<unsigned>(layout);
        return index<values.size() && values[index]>1 ? values[index] : 0;
    }
};
}
