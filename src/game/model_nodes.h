#pragma once
#include <iosfwd>

namespace ef {
class Scripts;
// The [NativeNode...] sections of native packages: props that follow a
// refitted hand and roots that stand higher. Works on the local poses of
// Transforms, so attached effects, shadows and parts without a replacement
// move along. Squad members and the characters of menus are covered. The
// game's own pose returns when a rule ends, unless the game wrote another.
// All functions run on the render thread. Without such a section there is
// no thread, hook or per-frame work.
namespace nodes {
void configure(const Scripts &scripts,std::ostream &log);
// After each presented frame. `hidden` while every Mod is hidden.
void publish(const Scripts &scripts,bool hidden);
void on_frame();
void report(std::ostream &log);
}
}
