#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// Engine-free part of the ink appearance: which of the game's own prefabs
// stands in for which.
namespace ef::ink {
enum Feature : unsigned {Weapon,Character,FeatureCount};
constexpr unsigned bit(Feature f) {return 1u<<f;}
inline constexpr const char *featureNames[]={"weapon","character"};

// The game's hash of a resource path. Only A to Z are folded and slashes
// count as they are.
class PathHash {
    uint64_t sums[2]{0x1505,0x1505};
    unsigned at{};
public:
    template<class C> constexpr PathHash &add(std::basic_string_view<C> text) {
        for (const C raw:text) {
            const auto c=uint64_t(raw>=C('A') && raw<=C('Z')?raw+32:raw);
            auto &sum=sums[at++&1];
            sum=sum*33^c;
        }
        return *this;
    }
    constexpr PathHash &add(std::string_view text) {return add<char>(text);}
    constexpr int64_t value() const {return int64_t((sums[1]*0x5d588b65+sums[0])&((1ull<<60)-1));}
};

inline constexpr std::string_view weapons="Assets/Beyond/DynamicAssets/Gameplay/Prefabs/Weapons/";
inline constexpr std::string_view characters="Assets/Beyond/DynamicAssets/Gameplay/Actors/PostModels/Characters/";
inline constexpr std::string_view extension=".prefab";
constexpr int64_t prefab_hash(std::string_view folder,std::string_view name) {
    return PathHash{}.add(folder).add(name).add(extension).value();
}

// A prefab of the game that replaces others.
struct Target {
    std::string_view folder,name;
    constexpr int64_t hash() const {return prefab_hash(folder,name);}
    std::string path() const {return std::string(folder).append(name).append(extension);}
};
enum : size_t {InkSword,InkFemale,InkMale,TargetCount};
inline constexpr std::array<Target,TargetCount> targets{{
    {weapons,"wpn_sword_0021_ink"},
    {characters,"chr_0003_endminfink_postmodel"},
    {characters,"chr_0002_endminmink_postmodel"}
}};

// The replacement of a prefab path. Refined weapons, unmasked characters
// and paths that are ink already have none.
struct PathSwap {
    Feature feature;
    size_t length;
    int64_t from;
    size_t target;
};
constexpr PathSwap path_swap(Feature feature,std::string_view folder,std::string_view name,size_t target) {
    return {feature,folder.size()+name.size()+extension.size(),prefab_hash(folder,name),target};
}
inline constexpr PathSwap pathSwaps[]={
    path_swap(Weapon,weapons,"wpn_sword_0021",InkSword),
    path_swap(Character,characters,"chr_0003_endminf_postmodel",InkFemale),
    path_swap(Character,characters,"chr_0002_endminm_postmodel",InkMale)
};
constexpr std::optional<size_t> find_path(Feature feature,std::u16string_view path) {
    for (const auto &swap:pathSwaps)
        if (swap.feature==feature && swap.length==path.size() && PathHash{}.add(path).value()==swap.from) return swap.target;
    return {};
}

// Whether this version of the game has a target, asked once per target and
// session. While the resource system still starts, the answer is open.
class Shelf {
public:
    enum State : uint8_t {Unknown,Present,Missing};
    template<class Ready,class Exists> bool has(size_t target,Ready ready,Exists exists) {
        auto &state=states[target];
        if (state==Unknown) {
            if (!ready()) return false;
            // A check that fails is final as well.
            state=Missing;
            if (exists(targets[target].hash())) state=Present;
        }
        return state==Present;
    }
    State state(size_t target) const {return states[target];}
private:
    std::array<State,TargetCount> states{};
};
}
