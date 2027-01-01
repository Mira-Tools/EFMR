#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// [NativeSound...]: a sound that scripts start and stop by name.
namespace ef {
struct ScriptSound {
    enum Bus : uint8_t { Effects, Voice, Music } bus{};
    // How a start picks one of several files.
    enum Pick : uint8_t { NoRepeat, Random, InOrder } pick{};
    // The declaring file and section, for the log.
    std::string source,section;
    std::vector<std::filesystem::path> files;
    float volume=1;
    std::array<float,2> pitch{1,1}; // each start takes a value in between
    bool loop{},spatial{},duck{};
    // The prefab of the character it belongs to, without "(Clone)", and one
    // of its bones. Empty for the character in control and its chest.
    std::string model,bone;
    float closest=1,farthest=20; // metres: full volume up to the first, silence from the second
    float cooldown{},fade=.05f;
    bool operator==(const ScriptSound &) const=default;
};
// What a start of a sound plays. Frame thread only.
struct SoundTurn {
    double ready{};       // when the cooldown ends, in seconds
    uint32_t last=UINT32_MAX;
    struct Choice {uint32_t file{};float pitch=1;};
    // Nothing during the cooldown. `chance` is any random number.
    std::optional<Choice> take(const ScriptSound &s,double now,uint32_t chance) {
        const auto count=uint32_t(s.files.size());
        if (!count || now<ready) return {};
        ready=now+s.cooldown;
        const uint32_t draw=chance>>8;
        if (s.pick==ScriptSound::InOrder) last=last>=count-1?0:last+1;
        else if (s.pick==ScriptSound::Random || count==1 || last>=count) last=draw%count;
        else last=(last+1+draw%(count-1))%count;
        return Choice{last,s.pitch[0]+(s.pitch[1]-s.pitch[0])*float(chance&255)/255};
    }
};
struct SoundEvent {uint32_t sound{};bool stop{};};
}
