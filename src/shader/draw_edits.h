#pragma once
#include "shader.h"
#include <algorithm>

namespace ef {
// Edits of one draw that any fragment program can carry: coordinates moved
// in front of the game's sampling. They go on top of a program that already
// has its material variant, so the two stay independent of each other.
struct FragmentEdits {
    // A base texture by its descriptor in the game's program.
    struct Slot {
        u32 set=UINT32_MAX,binding=UINT32_MAX;
        bool operator==(const Slot &) const=default;
    };
    std::array<Slot,3> textures;
    bool uv0{};            // every read of UV0
    bool glow{},cutout{};  // the maps that a material variant reads
    u32 set{},offset{};    // the added uniform block, see DrawEdits::rows
    bool coordinates() const {
        return uv0 || glow || cutout || std::any_of(textures.begin(),textures.end(),[](const Slot &s){return s.set!=UINT32_MAX;});
    }
};
// Empty when some read of the coordinates cannot be moved.
std::vector<u32> edit_fragment(std::span<const u32> words,const FragmentEdits &edit,std::string &error);
} // namespace ef
