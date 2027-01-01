#pragma once
#include <filesystem>
#include <string>
#include <string_view>

// efmr-login.ini: who stands on the title screen (docs/login.md).
namespace ef::login {
struct Settings {
    bool present{},enabled=true,valid=true;
    std::string character; // the game's name, empty for the administrator
    std::string motion;    // the name of a clip, empty for an idle motion
    // Also without a character: a tool can then ask who there is to choose.
    bool active() const {return present && enabled;}
    bool operator==(const Settings &) const=default;
};
Settings parse_settings(std::string_view text);
// A malformed file keeps previous and marks it invalid.
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept;
}
