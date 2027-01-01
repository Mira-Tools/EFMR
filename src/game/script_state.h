#pragma once
#include "script/game_values.h"
#include <cstdint>
#include <iosfwd>

namespace ef {
class Scripts;
namespace state {
struct Now;
// Combat ends and starts again between two attacks, and rain between two
// updates of the sensor. A change counts once it has lasted.
struct Steady {
    static constexpr uint64_t hold=300; // milliseconds
    bool value{},waiting{};
    uint64_t since{};
    void start(bool now) {value=now;waiting=false;}
    bool update(bool now,uint64_t ms) {
        if (now==value) waiting=false;
        else if (!waiting) {waiting=true;since=ms;}
        else if (ms-since>=hold) start(now);
        return value;
    }
};
// Turns the readings into what scripts see.
class Observer {
    Steady combat,boss,rain,snow;
    bool primed{};
public:
    GameValues step(const Now &now,uint64_t ms);
    void forget() {primed=false;}
};

// Samples the game while a loaded script reads one of the values. Otherwise
// there is no thread, hook or per-frame work. Render thread only.
void configure(const Scripts &scripts,std::ostream &log);
void on_frame();
GameValues values();
void report(std::ostream &log);
}
}
