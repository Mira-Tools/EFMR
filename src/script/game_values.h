#pragma once
#include <array>
#include <cstddef>
#include <string_view>

namespace ef {
// What the game is doing, for script expressions (docs/game-state.md). All
// zero until something reads one of them and the game has answered.
enum class GameValue : unsigned char {
    Ready,InWorld,InUi,InCutscene,Loading,InCombat,InBossFight,Raining,RainIntensity,Snowing,SnowIntensity,Count
};
using GameValues=std::array<float,size_t(GameValue::Count)>;
inline constexpr std::array<std::string_view,size_t(GameValue::Count)> gameValueNames{
    "game_state_ready","game_in_world","game_in_ui","game_in_cutscene","game_loading","game_in_combat",
    "game_in_boss_fight","game_raining","game_rain_intensity","game_snowing","game_snow_intensity"};
// The index of the name, -1 for any other.
constexpr int game_value(std::string_view name) {
    if (name.starts_with("game_"))
        for (size_t i=0;i<gameValueNames.size();++i) if (gameValueNames[i]==name) return int(i);
    return -1;
}
}
