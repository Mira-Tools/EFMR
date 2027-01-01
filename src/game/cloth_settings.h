#pragma once
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// efmr-cloth.ini: how the game's cloth on the squad behaves (docs/cloth.md).
namespace ef::cloth {
// Numbers of a cloth component. All but the speed are factors of the value
// the game gives it, so one setting suits every character.
enum Value : unsigned {Gravity,Damping,Stiffness,Limit,Distance,Inertia,Wind,Radius,Weight,Speed,ValueCount};
struct Range {std::string_view name;float most;float low,high;};
// The name, the largest factor, and what the game accepts.
inline constexpr std::array<Range,ValueCount> ranges{{
    {"gravity",10,0,20},{"damping",10,0,1},{"stiffness",10,0,1},{"limit",10,0,180},{"distance",10,0,5},
    {"inertia",10,0,1},{"wind",10,0,2},{"radius",10,.001f,1},{"weight",1,0,1},{"max_speed",20,0,20}
}};
struct Group {
    std::string name;
    std::vector<std::string> bones; // parts of plain names of root bones, empty for all
    std::array<std::optional<float>,ValueCount> values;
    bool operator==(const Group &) const=default;
};
struct Settings {
    bool present{},enabled=true,valid=true;
    bool motionOnly{};              // only while a performance plays
    std::vector<Group> groups;      // the first that fits a cloth counts
    const Group *find(const std::vector<std::string> &roots) const;
    bool active() const {return present && enabled && !groups.empty();}
    bool operator==(const Settings &) const=default;
};
Settings parse_settings(std::string_view text);
// A malformed file keeps previous and marks it invalid.
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept;

// One number of the game with ours in its place.
struct Held {
    float game{},ours{};
    bool taken{};
    // What to write. A value that is not ours is a new one from the game.
    float take(float now,Value value,float setting) {
        if (!taken || now!=ours) game=now;
        taken=true;
        const auto &r=ranges[value];
        // Nothing the game itself uses is out of range.
        const float low=game<r.low?game:r.low,high=game>r.high?game:r.high;
        const float want=value==Speed?setting:game*setting;
        return ours=want<low?low:want>high?high:want;
    }
    // What to write back, nothing when the game changed it since.
    std::optional<float> leave(float now) {
        const bool mine=taken && now==ours;
        taken=false;
        return mine?std::optional(game):std::nullopt;
    }
};
}
