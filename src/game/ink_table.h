#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

// Engine-free part of the ink appearance: which of the game's own prefabs
// stands in for which.
namespace ef::ink {
enum Feature : unsigned {Weapon,Character,Effects,FeatureCount};
constexpr unsigned bit(Feature f) {return 1u<<f;}
inline constexpr const char *featureNames[]={"weapon","character","effects"};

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
inline constexpr std::string_view effects="Assets/Beyond/DynamicAssets/Gameplay/Effects/Prefabs/";
inline constexpr std::string_view extension=".prefab";
constexpr int64_t prefab_hash(std::string_view folder,std::string_view name) {
    return PathHash{}.add(folder).add(name).add(extension).value();
}

// A prefab of the game that replaces others.
struct Target {
    std::string_view folder,name;
    constexpr int64_t hash() const {return prefab_hash(folder,name);}
    // What the game passes around: the name of an effect, the path of a model.
    std::string text() const {
        return folder==effects?std::string(name):std::string(folder).append(name).append(extension);
    }
};
enum : size_t {
    InkSword,InkFemale,InkMale,
    InkStart1,InkStart2,InkStart3,InkStart32,InkStart33,InkCrack3,InkStart4,InkStart43,InkStart44,InkStart52,InkHit5,
    InkAir1,InkAirAttack,InkHit2,InkHit3,InkTrail,InkBash,TargetCount
};
inline constexpr std::array<Target,TargetCount> targets{{
    {weapons,"wpn_sword_0021_ink"},
    {characters,"chr_0003_endminfink_postmodel"},
    {characters,"chr_0002_endminmink_postmodel"},
    {effects,"p_fxbat_endminf_skin_ink_attack_01_start"},
    {effects,"p_fxbat_endminf_skin_ink_attack_02_start"},
    {effects,"p_fxbat_endminf_skin_ink_attack_03_start"},
    {effects,"p_fxbat_endminf_skin_ink_attack_03_start_02"},
    {effects,"p_fxbat_endminf_skin_ink_attack_03_start_03"},
    {effects,"p_fxbat_endminf_skin_ink_attack_03_crack"},
    {effects,"p_fxbat_endminf_skin_ink_attack_04_start"},
    {effects,"p_fxbat_endminf_skin_ink_attack_04_start_03"},
    {effects,"p_fxbat_endminf_skin_ink_attack_04_start_04"},
    {effects,"p_fxbat_endminf_skin_ink_attack_05_start_02"},
    {effects,"p_fxbat_endminf_skin_ink_attack_05_hit"},
    {effects,"p_fxbat_endminf_skin_ink_air_atk_start_01"},
    {effects,"p_fxbat_endminf_skin_ink_air_atk_start_atk"},
    {effects,"p_fxbat_endminf_skin_ink_common_hit_02"},
    {effects,"p_fxbat_endminf_skin_ink_common_hit_03"},
    {effects,"p_fxbat_endminf_skin_ink_attack_trail"},
    {effects,"p_fxgp_endminf_skin_ink_bash"}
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

// The effects of the female administrator that have an ink version. The
// game made none for the male one.
struct EffectName {std::string_view name;size_t target;};
inline constexpr EffectName effectNames[]={
    {"p_fxbat_endminf_attack_03_start_03",InkStart33},{"p_fxbat_endminf_attack_03_crack",InkCrack3},
    {"p_fxbat_endminf_attack_04_start",InkStart4},{"p_fxbat_endminf_attack_04_start_03",InkStart43},
    {"p_fxbat_endminf_attack_04_start_04",InkStart44},{"p_fxbat_endminf_attack_05_start_02",InkStart52},
    {"p_fxbat_endminf_attack_05_hit",InkHit5},{"p_fxbat_endminf_common_hit_02",InkHit2},
    {"p_fxbat_endminf_common_hit_03",InkHit3},{"p_fxbat_endminf_attack_trail",InkTrail},
    {"p_endminf_attack_01_start",InkStart1},{"p_endminf_attack_02_start",InkStart2},
    {"p_endminf_attack_03_start",InkStart3},{"p_endminf_attack_03_start_02",InkStart32},
    {"p_endminf_attack_04_start",InkStart4},{"p_endminf_attack_04_start_03",InkStart43},
    {"p_endminf_attack_04_start_04",InkStart44},{"p_endminf_attack_05_start_02",InkStart52},
    {"p_endminf_attack_05_hit",InkHit5},{"p_endminf_air_atk_start_01",InkAir1},
    {"p_endminf_air_atk_start_atk",InkAirAttack},{"p_endminf_attack_trail",InkTrail},
    {"p_endminf_trail",InkTrail},{"p_endminf_combo_skill_01_trail",InkTrail},
    {"p_endminf_attack_01_trail",InkTrail},{"p_endminf_attack_02_trail",InkTrail},
    {"p_endminf_attack_03_trail",InkTrail},{"p_endminf_attack_04_trail",InkTrail},
    {"p_endminf_attack_05_trail",InkTrail},{"p_fxgp_endminf_bash",InkBash}
};
inline constexpr auto effectHashes=[] {
    std::array<int64_t,std::size(effectNames)> hashes{};
    for (size_t i=0;i<hashes.size();++i) hashes[i]=PathHash{}.add(effectNames[i].name).value();
    return hashes;
}();
// Runs for every effect the game starts, so the common names go first.
constexpr std::optional<size_t> find_effect(std::u16string_view name) {
    constexpr std::string_view infix="endminf_";
    if (name.size()<15 || name.size()>35 || name[1]!=u'_') return {};
    bool ours=false;
    for (const size_t at:{size_t(2),size_t(7),size_t(8)}) {
        bool same=name.size()>at+infix.size();
        for (size_t i=0;same && i<infix.size();++i)
            same=(name[at+i]>=u'A' && name[at+i]<=u'Z'?name[at+i]+32:name[at+i])==infix[i];
        ours|=same;
    }
    if (!ours) return {};
    const auto hash=PathHash{}.add(name).value();
    for (size_t i=0;i<effectHashes.size();++i) if (effectHashes[i]==hash) return effectNames[i].target;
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
