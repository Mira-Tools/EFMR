#pragma once
#include <filesystem>
#include <iosfwd>
#include <string_view>

// Shows the layout the game has for touch screens in place of the one for
// keyboard and mouse (docs/phone-layout.md). Only the controls and the
// scripts of the interface get that answer. The game's input type stays what
// it is, and so do its checks of keys and pointer, the camera, the movement
// and what the game reports about the device. Without the option or its key
// there is no thread, hook or per-frame work.
namespace ef {
class Scripts;
struct Frame;
namespace phone {
// Render thread.
void configure(const std::filesystem::path &base,const Scripts &scripts,std::ostream &log);
void sample(const Frame &input,std::ostream &log);
void on_frame();
void report(std::ostream &log);
bool shortcut_enabled() noexcept;
struct Status {
    bool enabled{};
    // The state of the connection, the layout on screen and who chose it.
    const char *state="off",*shown="unknown",*by="none";
    unsigned keysLost{};
    // Interfaces this version of the game lacks.
    std::string_view missing;
};
Status status();
}
}
