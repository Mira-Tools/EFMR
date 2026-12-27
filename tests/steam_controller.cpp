#include "game/steam_mapping.h"

using namespace ef::triton;

int main() {
    Sample s;
    Input input;
    s.buttons=LeftTouch|LeftClick;
    input.update(s,true,false);
    s.buttons=LeftTouch; // A tap shorter than a game update.
    input.update(s,true,false);
    auto t=input.consume();
    if (!t.press || !t.down || !steam_button(t,22,1).value_or(false) ||
        !steam_button(t,19,0).value_or(false) || input.state.Gamepad.wButtons) return 1;
    if (steam_button(t,7,0)!=false || steam_button(t,11,0)) return 2;
    t=input.consume();
    if (!t.release || t.down || !steam_button(t,22,2).value_or(false)) return 3;
    t.dpad=XINPUT_GAMEPAD_DPAD_UP;
    if (steam_button(t,7,0) || steam_button(t,10,0)!=false) return 4;
    Swipe swipe;
    if (swipe.update(t)!=Swipe::Start || swipe.position.y!=0.5f) return 5;
    t.y=16384;
    if (swipe.update(t)!=Swipe::Move || swipe.delta.y!=0.25f) return 6;
    if (swipe.update({})!=Swipe::End || swipe.update({})!=Swipe::None) return 7;

    s.buttons=LeftClick|L4|R4|L5|R5|RightTouch;
    s.pad.wButtons=XINPUT_GAMEPAD_A;
    input.update(s,true,true);
    const auto &p=input.state.Gamepad;
    if (p.wButtons!=(XINPUT_GAMEPAD_BACK|XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_LEFT_THUMB|XINPUT_GAMEPAD_RIGHT_THUMB)
        || p.bLeftTrigger!=255 || p.bRightTrigger!=255 || p.sThumbRX || input.consume().steamInput) return 8;
    const auto serial=input.state.dwPacketNumber;
    input.update(s,true,true);
    if (input.state.dwPacketNumber!=serial) return 9;
    s.rightX=-4000;
    input.update(s,true,true);
    if (p.sThumbRX>=-XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE || input.state.dwPacketNumber==serial) return 10;
    s.pad.sThumbRX=23000;
    input.update(s,true,true);
    if (p.sThumbRX!=23000) return 11;
    input.update(s,false,true);
    if (input.consume().active || p.wButtons || p.sThumbRX || p.bRightTrigger) return 12;
    return 0;
}
