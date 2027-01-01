#pragma once
#include "shader.h"
#include <algorithm>

namespace ef {
// Edits of one draw that any fragment program can carry: coordinates moved
// in front of the game's sampling, and a dissolve along a plane through the
// mesh at rest. They go on top of a program that already has its material
// variant, so each combination stays independent of the others.
struct FragmentEdits {
    // A base texture by its descriptor in the game's program.
    struct Slot {
        u32 set=UINT32_MAX,binding=UINT32_MAX;
        bool operator==(const Slot &) const=default;
    };
    std::array<Slot,3> textures;
    bool uv0{};            // every read of UV0
    bool glow{},cutout{};  // the maps that a material variant reads
    bool dissolve{},edge{}; // edge: light along the front, in colour passes
    u32 set{},offset{};    // the added uniform block, see DrawEdits::rows
    u32 location{};        // varying that carries the position at rest
    bool coordinates() const {
        return uv0 || glow || cutout || std::any_of(textures.begin(),textures.end(),[](const Slot &s){return s.set!=UINT32_MAX;});
    }
};
// Empty when some read cannot be moved, or a pass could not discard.
std::vector<u32> edit_fragment(std::span<const u32> words,const FragmentEdits &edit,std::string &error);
// Forwards a position attribute unchanged. Empty if the input is missing or
// the output location is taken.
std::vector<u32> expose_position(std::span<const u32> words,u32 input,u32 output,std::string &error);
// For passes that only write depth and have no fragment program.
std::vector<u32> empty_fragment();
} // namespace ef
