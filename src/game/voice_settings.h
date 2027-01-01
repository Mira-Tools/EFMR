#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// efmr-voices.ini: which language a speaker uses (docs/voices.md).
namespace ef::voices {
// In the order of the game's own list.
enum Language : int8_t {Chinese,English,Japanese,Korean,LanguageCount};
inline constexpr std::array<std::string_view,LanguageCount> languageNames{"chinese","english","japanese","korean"};
using Choice=std::pair<std::string,Language>; // the game's name of a speaker
struct Settings {
    bool present{},enabled=true,valid=true;
    bool shortLines=true;  // lines that the sound engine plays by events
    std::vector<Choice> speakers;
    // Packages of recordings by the name of their file, the best first.
    std::vector<std::pair<std::string,bool>> packs;
    // Also without a speaker: the log then tells the names of those who talk.
    bool active() const {return present && enabled;}
    bool operator==(const Settings &) const=default;
};
Settings parse_settings(std::string_view text);
// A malformed file keeps previous and marks it invalid.
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept;

// What became of the recordings of one language.
enum class Pack : uint8_t {Unknown,Absent,Failed,Loaded};
std::string_view pack_name(Pack pack);

// What to tell the game. It keeps one language per speaker and cannot
// forget one, so a speaker who no longer has a choice is given the language
// that everybody uses, and again whenever that changes.
struct Routes {
    std::vector<Choice> given;    // every speaker ever told, as last told
    // The languages that `settings` needs beside the one in use.
    static std::array<bool,LanguageCount> needed(const Settings &settings,int current);
    // The speakers to tell now. A language without recordings is left out.
    std::vector<Choice> update(const Settings &settings,int current,const std::array<Pack,LanguageCount> &packs);
    // Another language than the one in use, or -1.
    int of(std::string_view speaker,int current) const;
};
}
