#pragma once
#include "uid/unity.h"
#include <iosfwd>

namespace ef::dualsense {
// Rewired selects a driver when the joystick is first enumerated.
bool install(const uid::UnityApi &api,HMODULE game,void *domain);
void report(std::ostream &log);

using FindDriver=int (*)(int vendor,int product,void *exclusions,const void *method);
bool attach(FindDriver target);
}
