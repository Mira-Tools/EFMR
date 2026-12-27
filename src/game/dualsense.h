#pragma once
#include <iosfwd>

namespace ef::dualsense {
// Rewired selects a driver when the joystick is first enumerated.
void connect();
void report(std::ostream &log);

using FindDriver=int (*)(int vendor,int product,void *exclusions,const void *method);
bool attach(FindDriver target);
}
