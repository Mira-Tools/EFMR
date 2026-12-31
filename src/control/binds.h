#pragma once
#include "script/scripts.h"
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ef::camera {struct Settings;}
namespace ef::dance {struct Settings;}
namespace ef::control {
// A shortcut of the user's own for an animation, a button or a slider of a
// native menu: one line of efmr-binds.ini (docs/control.md).
struct Bind {
    enum Kind : uint8_t {Play,Stop,Toggle,Button,Slider} kind{};
    // As listed, such as "ctrl 1", with the script key names. pressed is the
    // same press for the key reader, which then rejects other modifiers.
    std::string chord,key,pressed;
    // The declaring file and section in lower case, and the action.
    std::string source,section,action;
    u32 control{};
    bool secondary{};
    float step{};
    // Set for each script set: the animation or menu, and who has the key.
    std::optional<u32> target;
    std::optional<KeyClaim> claim;
    std::string row;
    bool active() const {return target && !claim && row.empty();}
    enum Press : uint8_t {Waiting,Up,Down} press{};
    float repeat{};
};

struct BindFile {
    std::vector<Bind> binds;
    // The first line that is wrong, from 1; 0 when the file is accepted.
    size_t wrong{};
};
BindFile parse_binds(std::string_view text);

// Reads the user's shortcuts and turns presses into the same actions that the
// control pipe takes. Without the file every call returns at once. Render
// thread only.
class Binds {
    std::vector<Bind> binds;
    std::vector<ControlAction> queue;
    // The bind of each queued action.
    std::vector<size_t> owners;
    bool primed{};
    void act(size_t index,Scripts &scripts,std::ostream *log);
public:
    // Reads the file again and finds the targets in the loaded scripts. A
    // malformed file keeps the previous shortcuts.
    void configure(const std::filesystem::path &base,const Scripts &scripts,const camera::Settings &cam,
                   const dance::Settings &motion,bool hunting,std::ostream &log);
    bool empty() const {return binds.empty();}
    std::span<const Bind> list() const {return binds;}
    // A frame without key input forgets held keys. log takes the outcomes.
    void sample(const Frame &frame,Scripts &scripts,std::ostream *log);
    // Buttons and sliders for this frame's scripts.
    std::span<const ControlAction> actions() const {return queue;}
    // The same actions after the scripts ran. Pending ones stay queued.
    void finish(std::span<const ControlAction> done,std::ostream *log);
};
}
