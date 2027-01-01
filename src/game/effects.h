#pragma once
#include <iosfwd>

namespace ef {
class Scripts;
// The [NativeEffect...] sections of native packages: effects of the game
// that hang on a bone for as long as a script wants them. The game loads,
// animates and recycles them, this module only asks for one and ends it.
// All functions run on the render thread. Without such a section there is
// no thread, hook or per-frame work.
namespace effects {
void configure(const Scripts &scripts,std::ostream &log);
// After each presented frame. `hidden` while every Mod is hidden.
void publish(const Scripts &scripts,bool hidden);
void on_frame();
void report(std::ostream &log);
}
}
