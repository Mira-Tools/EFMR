#pragma once
#include <windows.h>
#include <Xinput.h>
#include <cstdint>
#include <memory>
#include <span>

namespace ef::triton {
enum Button : uint32_t {
    A=1u<<0,B=1u<<1,X=1u<<2,Y=1u<<3,Quick=1u<<4,R3=1u<<5,View=1u<<6,R4=1u<<7,
    R5=1u<<8,RB=1u<<9,Down=1u<<10,Right=1u<<11,Left=1u<<12,Up=1u<<13,Menu=1u<<14,L3=1u<<15,
    Steam=1u<<16,L4=1u<<17,L5=1u<<18,LB=1u<<19,RightStickTouch=1u<<20,RightTouch=1u<<21,
    RightClick=1u<<22,RightTriggerClick=1u<<23,LeftStickTouch=1u<<24,LeftTouch=1u<<25,
    LeftClick=1u<<26,LeftTriggerClick=1u<<27,RightGripTouch=1u<<28,LeftGripTouch=1u<<29
};

struct Sample {
    XINPUT_GAMEPAD pad{};
    uint32_t buttons{};
    // Both pads and sticks use signed coordinates, positive Y up.
    int16_t leftX{},leftY{},rightX{},rightY{};
};

bool decode(std::span<const uint8_t> report,Sample &out);

// All calls, including rumble, run on the input worker.
class Reader {
    struct State;
    std::unique_ptr<State> state;
public:
    Reader();
    ~Reader();
    bool poll(bool direct,bool focused,Sample &out);
    void rumble(uint16_t low,uint16_t high);
    size_t interfaces() const;
};
}
