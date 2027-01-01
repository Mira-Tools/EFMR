#pragma once
#include "dash_state.h"
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

// Lets the picture of a special dash go on for as long as the player keeps
// sprinting, as efmr-dash.ini asks (docs/dash.md). The game is only read:
// it leaves its dash when it always did, takes its dash energy, moves the
// character and ends the sprint. Afterwards the bones of the model repeat a
// stretch of the motion that was seen a moment ago, until the sprint ends
// or anything else begins. Without the file there is no thread, hook or
// per-frame work.
namespace ef::dash {
// Render thread.
void configure(const std::filesystem::path &base,std::ostream &log);
void on_frame();
void report(std::ostream &log);

struct Character {
    std::string name;
    Support support{};
    std::string reason; // why not, if so
    bool on{},present{}; // goes on, and is in the squad
    bool operator==(const Character &) const=default;
};
struct Status {
    std::string state;     // of the connection
    bool enabled{};
    std::string holding;   // whose motion goes on now
    uint64_t holds{},laps{},refused{};
    double seconds{};
    std::vector<std::pair<std::string_view,uint64_t>> released; // by reason
    std::vector<Character> characters;
    std::string missing;
};
// Any thread.
Status status();
}
