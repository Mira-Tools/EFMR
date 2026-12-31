#pragma once
#include <iosfwd>

namespace ef::damage_text {
// The numbers that the game shows when health changes. Hidden, the two
// panels that create them do not hear of the change; the change itself is
// not touched, and its event is never read.
// configure, on_frame and report run on the render thread.
void configure(bool shown,std::ostream &log);
void on_frame();
void report(std::ostream &log);
}
