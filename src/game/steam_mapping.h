#pragma once
#include "steam_controller.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>

namespace ef::triton {
// Beyond.Input.GamepadKeyCode and KeyCodeState. A pad without a Sony
// extension normally uses View (19) as its TouchPanel (22) button.
inline std::optional<bool> steam_button(const Touch &t,int code,int phase) {
    if (code==22 || code==19) {
        if ((phase==0 && t.down) || (phase==1 && t.press) || (phase==2 && t.release)) return true;
    }
    // Steam's stock layout duplicates the D-pad on the left trackpad.
    // Do not consume a simultaneous press of the physical D-pad.
    if (code>=7 && code<=10 && (t.touch || t.down || t.release) && !(t.dpad&(1u<<(code-7)))) return false;
    return {};
}

struct Swipe {
    enum Event {None,Start,Move,End};
    struct Point {float x{},y{};} position,delta;
    bool tracking{};
    Event update(const Touch &t) {
        if (!t.active || !t.touch || t.down) {
            const auto event=tracking?End:None;
            tracking=false;
            return event;
        }
        Point point{0.5f+t.x/65536.f,0.5f+t.y/65536.f};
        delta=tracking?Point{point.x-position.x,point.y-position.y}:Point{};
        position=point;
        const auto event=tracking?Move:Start;
        tracking=true;
        return event;
    }
};

// The thumbstick always wins over the right pad. Translate pad movement,
// not its absolute position, to a turn and stop when the finger lifts.
struct Mapping {
    bool tracking{};
    int x{},y{};
    float dx{},dy{};
    static SHORT axis(float speed) {
        if (std::abs(speed)<1200) return 0;
        return SHORT(std::clamp(speed+std::copysign(8500.f,speed),-32767.f,32767.f));
    }
    XINPUT_GAMEPAD map(const Sample &s) {
        auto result=s.pad;
        if (s.buttons&LeftClick) result.wButtons|=XINPUT_GAMEPAD_BACK;
        if (s.buttons&L4) result.wButtons|=XINPUT_GAMEPAD_LEFT_THUMB;
        if (s.buttons&(R4|RightClick)) result.wButtons|=XINPUT_GAMEPAD_RIGHT_THUMB;
        if (s.buttons&L5) result.bLeftTrigger=255;
        if (s.buttons&R5) result.bRightTrigger=255;
        const bool turn=(s.buttons&RightTouch) &&
            std::abs(int(result.sThumbRX))<XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE &&
            std::abs(int(result.sThumbRY))<XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE;
        if (turn && tracking) {
            dx=dx*0.75f+(s.rightX-x)*8.f;
            dy=dy*0.75f+(s.rightY-y)*8.f;
            result.sThumbRX=axis(dx);
            result.sThumbRY=axis(dy);
        } else dx=dy=0;
        x=s.rightX;
        y=s.rightY;
        tracking=turn;
        return result;
    }
};

// One producer (the HID reader), one consumer (the game's input update).
// A quick press can start and end between two updates.
struct Input {
    Touch touch;
    bool pressed{},previous{};
    XINPUT_STATE state{};
    Mapping mapping;

    void update(const Sample &s,bool active,bool direct) {
        if (!active) {
            mapping={};
            touch={};
            pressed=previous=false;
        } else {
            const bool down=s.buttons&LeftClick;
            pressed|=down && !touch.down;
            touch={true,!direct,down,false,false,bool(s.buttons&LeftTouch),s.leftX,s.leftY,WORD(s.pad.wButtons&15)};
        }
        if (!direct) return;
        const auto pad=active?mapping.map(s):XINPUT_GAMEPAD{};
        if (std::memcmp(&state.Gamepad,&pad,sizeof(pad))) {
            state.Gamepad=pad;
            ++state.dwPacketNumber;
        }
    }

    Touch consume() {
        auto frame=touch;
        frame.down|=pressed;
        frame.press=frame.down && !previous;
        frame.release=!frame.down && previous;
        previous=frame.down;
        pressed=false;
        return frame;
    }
};
}
