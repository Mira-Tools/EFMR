#pragma once
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

// Gives single speakers another voice language, and single lines a recording
// from a package, as efmr-voices.ini asks (docs/voices.md). Long recordings
// and story scenes follow it with their length and the movement of the lips,
// short lines with their sound. Without the file there is no thread, hook or
// per-frame work.
namespace ef::voices {
// For the control channel.
struct Status {
    std::string state{"off"};   // off, waiting, starting, active or unavailable
    std::string language;       // that everybody uses, empty while unknown
    std::string shortLines{"off"}; // off, idle while nobody needs it, following or unavailable
    std::vector<std::pair<std::string,std::string>> languages; // and what became of their recordings
    std::vector<std::string> heard; // speakers so far
    struct Package {
        std::string file,name,version,author,error;
        uint64_t entries{},recognised{},used{};
        bool enabled{};
        std::vector<std::string> problems;
    };
    std::vector<Package> packages;
    uint64_t translated{},supplied{},failures{};
    std::string missing;
};
// Render thread.
void configure(const std::filesystem::path &base,std::ostream &log);
void on_frame();
void report(std::ostream &log);
Status status();
}
