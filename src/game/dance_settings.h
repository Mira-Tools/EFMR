#pragma once
#include "motion/chain.h"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace ef::dance {
enum Key : unsigned {Toggle,Pause,Next,Previous,KeyCount};
inline constexpr std::string_view keyNames[KeyCount]={"play","pause","next","previous"};
struct Settings {
    // The file exists. Without it the module stays disconnected until a
    // tool asks for a performance.
    bool present{},enabled=true,valid=true;
    std::array<int,KeyCount> keys{};      // virtual keys, 0 when unbound
    std::array<std::string,KeyCount> names;
    std::string folder="Motions";         // beside the runtime
    bool loop{},camera=true,music=true,face=true;
    bool squad{};                         // a solo is danced by all four
    bool stopOnMove=true,stopInFight=true;
    float volume=.6f,fade=.4f;
    float cameraDistance=1,cameraHeight=0,cameraFov=0; // factor, metres, degrees
    bool skirt=true;                      // swing what no cloth moves
    std::vector<std::string> skirtBones;  // parts of bone names, empty for a ring of strands
    motion::SkirtSettings skirtShape;
    bool operator==(const Settings &) const=default;
};
Settings parse_settings(std::string_view text);
// efmr-motion.ini beside the runtime. A malformed file keeps previous and
// marks it invalid.
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept;
}
