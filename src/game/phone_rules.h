#pragma once
#include <algorithm>
#include <cstdint>
#include <iosfwd>
#include <iterator>
#include <string>
#include <vector>

namespace ef {
class Scripts;
struct Frame;
// The phone layout (docs/phone-layout.md): what the game's interface shows
// for which input, and who decides. The engine side is phone_layout.h.
namespace phone {
// Beyond.DeviceInfo.InputType.
enum Input : int {Unknown=-1,Keyboard,Touch,Controller};
// The input whose layout is on screen. The phone layout takes the place of
// the one for keyboard and mouse only. A controller needs its own, with the
// focus and the button hints the game moves through.
constexpr int layout(bool on,int input) {return on && input==Keyboard?Touch:input;}
// Beyond.UI.UIStyleInputValidType: 0 is every input, 1 to 3 one of them, 4
// to 6 all but one, from the last back to the first.
constexpr bool shows(int type,int input) {
    if (type>=1 && type<=3) return input==type-1;
    return type<4 || type>6 || input!=6-type;
}
// Beyond.UI.UIStyleInputValidTypeMask, which starts at bit 1.
constexpr bool matches(int mask,int input) {return mask>>(input+1)&1;}

enum class By : uint8_t {Nobody,Settings,Key,Game};
constexpr const char *by_name(By by) {
    constexpr const char *names[]={"none","settings","key","game"};
    return names[size_t(by)];
}
constexpr const char *layout_name(int input) {
    return input==Keyboard?"keyboard":input==Touch?"touch":input==Controller?"controller":"unknown";
}

// Which layout is up. Nothing competes with the game for it: the game alone
// tells which device is in use and lays everything out when that changes. It
// asks for the layout while it does, so this has to act only after a switch
// of its own, and once more when the keyboard is back in use, because the
// game then announced the keyboard to the scripts of the interface.
struct Board {
    bool on{},due{};
    int input=Unknown;
    By by=By::Nobody;
    unsigned waited{};
    // Frames to wait for a change of device that the game is in the middle
    // of. The player gets the layout back even if that never ends.
    static constexpr unsigned patience=300;
    int shown() const {return layout(on,input);}
    // Once per frame. True when the interface has to be laid out again.
    bool step(bool wanted,By asked,int now,bool changing) {
        if (input!=Unknown && now!=input) {
            if (layout(on,now)!=shown()) by=By::Game;
            due=layout(on,now)!=now;
        }
        input=now;
        if (wanted==on && !due) {
            waited=0;
            return false;
        }
        if (changing && waited<patience) {
            ++waited;
            return false;
        }
        waited=0;
        const int before=shown();
        const bool again=due;
        due=false;
        if (wanted==on) return again;
        on=wanted;
        by=asked;
        return shown()!=before;
    }
};

// The skill button of the touch layout takes the way from the button to the
// pointer for that of the finger: past this radius the skill is called off.
// A key has no finger, and its pointer is anywhere. While a key holds the
// button the radius covers the screen. Scaled by a power of two, so that the
// next pointer finds the same number again.
constexpr float reach=0x1p40f;
constexpr float press_radius(float radius,bool key) {
    const bool wide=radius>=0x1p30f;
    return key==wide?radius:key?radius*reach:radius/reach;
}

// Actions that had a working key and have none any more. Both sorted.
inline std::vector<std::string> lost_keys(const std::vector<std::string> &before,const std::vector<std::string> &after) {
    std::vector<std::string> out;
    std::set_difference(before.begin(),before.end(),after.begin(),after.end(),std::back_inserter(out));
    return out;
}

// The switch and phone_layout_key, which flips it. As with the outline, a
// press is a choice to keep: the caller saves it. Render thread only.
class Shortcut {
    std::string key;
    bool held{},shown{};
public:
    // Every load and reload starts from the saved option.
    void configure(const Scripts &scripts,std::ostream &log);
    // True once for each press that flipped the switch.
    bool sample(const Frame &input);
    bool enabled() const {return !key.empty();}
    bool on() const {return shown;}
};
}
}
