#pragma once
#include "login_settings.h"
#include <iosfwd>
#include <vector>

// Puts another character of the game on the title screen, as efmr-login.ini
// asks (docs/login.md). Only the picture on this computer changes. Without
// the file there is no thread, hook or per-frame work.
namespace ef::login {
struct Status {
    // off, connecting, unavailable, or how far the title screen is.
    std::string_view state;
    std::string wanted,wantedMotion; // the settings
    std::string character,motion;    // on the screen now
    bool automatic{};
    std::string problem;
    std::vector<std::string> characters,motions;
    std::string motionsOf;
};
// Render thread.
void configure(const std::filesystem::path &base,std::ostream &log);
void on_frame();
void report(std::ostream &log);
// Also has the motions of the chosen character looked up for the next time.
Status status();
}
