#pragma once
#include "motion/chain.h"
#include "motion/library.h"
#include "motion/stage.h"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>

namespace ef::dance {
enum Key : unsigned {
    Toggle,Pause,Next,Previous,
    // Whom the others move: the whole stage or one dancer.
    PlaceNext,PlaceLeft,PlaceRight,PlaceForward,PlaceBack,PlaceUp,PlaceDown,PlaceTurnLeft,PlaceTurnRight,PlaceReset,
    // Takes the part of a dancer under the cursor and pulls it along.
    Drag,
    KeyCount
};
inline constexpr std::string_view keyNames[KeyCount]={"play","pause","next","previous",
    "place_next","place_left","place_right","place_forward","place_back","place_up","place_down",
    "place_turn_left","place_turn_right","place_reset","drag"};
// The stage, then the dancers by number.
using Places=std::array<motion::Spot,1+motion::maxCast>;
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
    // Dancers 2 and up for performances that name none. Who is not in the
    // squad is brought in for the dance.
    std::array<std::string,motion::maxCast> cast;
    bool standIns=true;
    Places places{};
    bool ground=true;                     // who is moved stands on the ground there
    bool operator==(const Settings &) const=default;
};
Settings parse_settings(std::string_view text);
// The text of the file with other places. Everything else stays as it is.
std::string with_places(std::string_view text,const Places &places);
// efmr-motion.ini beside the runtime. A malformed file keeps previous and
// marks it invalid.
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept;
}
