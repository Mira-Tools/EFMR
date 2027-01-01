#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace ef {
// The Mod folders that the control channel lists (docs/control.md). A folder
// with a manifest is a pack. Other scripts belong to the outermost folder
// below Mods that holds a script itself, or stand alone in Mods.
struct Pack {
    static constexpr uint32_t none=UINT32_MAX;
    // Relative to the folder that contains Mods, as on disk.
    std::string path;
    bool enabled=true;
    // Its script keys respond, unless the menu_only setting is on.
    bool keys=true;
    // It has a manifest.
    bool native{};
    uint32_t scripts{},bindings{};
};
// `user` reads, binds or calls something that only the providers define. Without all of them it does not work as made.
struct PackNeed {
    uint32_t user{};
    std::vector<uint32_t> providers;
    std::string name;
};
// The user's choices for this session, by pack path in lower case. The files
// stay as they are, and a restart forgets them.
struct PackChoices {
    std::set<std::string> disabled;
    std::map<std::string,bool> keys;
    bool operator==(const PackChoices &) const=default;
};
// What the scripts of one pack cost on the CPU while something measures.
struct PackCost {
    uint64_t ns{},draws{};
};
// Needs that would break if the packs in `off` were switched off, by index.
std::vector<const PackNeed *> broken_needs(const std::vector<Pack> &packs,const std::vector<PackNeed> &needs,
                                           const std::set<uint32_t> &off);
}
