#pragma once
#include <iosfwd>

namespace ef {
class Scripts;
// The [NativeSound...] sections of native packages (docs/native-sound.md).
// The game's own mixer takes no sounds from outside, so these go to the
// output next to it, at the volumes set in the game. Without such a section
// there is no thread, hook or per-frame work.
namespace sounds {
// Render thread.
void configure(const Scripts &scripts,std::ostream &log);
// After each presented frame. `hidden` while every Mod is hidden.
void publish(Scripts &scripts,bool hidden);
void on_frame();
void report(std::ostream &log);
// What the music of a performance should be multiplied with now.
float duck();
}
}
