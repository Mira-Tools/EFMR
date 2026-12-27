#pragma once
#include "triton_hid.h"
#include "uid/unity.h"
#include <iosfwd>

namespace ef::triton {
bool start(bool direct,std::ostream &log);
bool install_panel(const uid::UnityApi &api,HMODULE game,void *domain);
void report(std::ostream &log);

// Snapshot for one game input update. The Steam Input path leaves all
// conventional controls and rumble to Steam.
struct Touch {
    bool active{},steamInput{},down{},press{},release{},touch{};
    int16_t x{},y{};
    WORD dpad{};
};
Touch read_touch();
}
