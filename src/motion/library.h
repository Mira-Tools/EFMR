#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// The performances in a folder, one folder each. Engine-free.
namespace ef::motion {
inline constexpr size_t maxDancers=4,maxSets=512;
struct Set {
    std::string id;     // the folder's name, UTF-8
    std::string name;   // what to show, UTF-8
    std::filesystem::path folder;
    std::vector<std::filesystem::path> motions; // one per dancer
    std::vector<std::filesystem::path> faces;   // may be shorter, or empty
    std::filesystem::path camera,music,model;
    double audioOffset{}; // music time = motion time + offset
    float volume=1;       // of the music, on top of the player's setting
    bool loop{};          // repeats unless the player ends it
};
// A file that tools/migration wrote, see baked.h.
bool converted(const std::filesystem::path &file);
// Reads one folder. set.ini names the files and is shared with other tools.
// Without it the names and kinds of the files decide. False when the folder
// holds neither a motion nor a camera, with the reason in `problem`.
bool read_set(const std::filesystem::path &folder,Set &out,std::string &problem);
// Every usable folder below the root, sorted by name.
std::vector<Set> read_library(const std::filesystem::path &root,std::vector<std::string> &problems);
}
