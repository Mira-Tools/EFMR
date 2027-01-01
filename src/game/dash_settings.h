#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// efmr-dash.ini: whose special dash goes on (docs/dash.md).
namespace ef::dash {
struct Settings {
    bool present{},enabled{},valid=true;
    std::vector<std::pair<std::string,bool>> characters; // in lower case
    bool active() const {return present && enabled;}
    // What the file says about a character, if it names it.
    std::optional<bool> says(std::string_view character) const;
    bool operator==(const Settings &) const=default;
};
Settings parse_settings(std::string_view text);
// A malformed file keeps previous and marks it invalid.
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept;
// chr_0000_example from the name of any of its models or outfits, or the
// name as it is.
std::string character_of(std::string_view prefab);
}
