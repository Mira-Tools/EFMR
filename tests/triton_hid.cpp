#include "game/triton_hid.h"
#include <array>
#include <cstdio>
#include <string_view>

using namespace ef::triton;

int main(int argc,char **argv) {
    if (argc==2 && std::string_view(argv[1])=="--probe") {
        Reader reader;
        Sample sample;
        bool active=false;
        for (int pass=0;pass<50;++pass) {
            active|=reader.poll(false,true,sample);
            Sleep(4);
        }
        std::printf("Read-only Steam Controller interfaces: %zu, state received: %d\n",reader.interfaces(),active);
        if (reader.poll(false,false,sample) || reader.interfaces()!=0 || sample.buttons) return 10;
        return 0;
    }
    // Standard buttons, a back paddle and the left pad are independent.
    std::array<uint8_t,54> r{0x42,1,0x41,0x20,0x02,0x06,0,0x40,0xff,0x7f,
                            0,0x80,0xff,0x7f,1,0,0xff,0xff,1,0,2,0,3,0,4,0,5,0,6,0};
    Sample s;
    if (!decode(r,s) || s.buttons!=(A|View|Up|L4|LeftClick|LeftTouch) ||
        s.pad.wButtons!=(XINPUT_GAMEPAD_A|XINPUT_GAMEPAD_BACK|XINPUT_GAMEPAD_DPAD_UP)) return 1;
    if (s.pad.sThumbLX!=-32768 || s.pad.sThumbLY!=32767 || s.pad.sThumbRX!=1 || s.pad.sThumbRY!=-1 ||
        s.pad.bLeftTrigger!=128 || s.pad.bRightTrigger!=255) return 2;
    if (s.leftX!=1 || s.leftY!=2 || s.rightX!=4 || s.rightY!=5) return 3;
    auto shortReport=std::span(r).first(46);
    if (decode(shortReport,s)) return 4;
    r[0]=0x45;
    if (!decode(shortReport,s) || s.leftX!=1 || s.rightY!=5) return 5;
    r[0]=0x47;
    r[2]=r[3]=r[4]=r[5]=0;
    if (!decode(shortReport,s) || s.leftX!=2 || s.leftY!=3 || s.rightX!=5 || s.rightY!=6 ||
        s.buttons || s.pad.wButtons) return 6;
    if (decode({},s) || decode(shortReport.first(45),s)) return 7;
    r[0]=0x43;
    if (decode(r,s)) return 8;
    return 0;
}
