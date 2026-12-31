#pragma once
#include <iosfwd>

namespace ef {
class Scripts;
// The [NativeEngineMaterial...] sections of native packages: properties,
// keywords, passes and the queue of the game's own materials. Right before
// the game collects the renderers of a model, the renderer of a named mesh
// gets a private copy of its material. The game takes that copy for the
// original, so hits, dissolves and other effects start from it. Draws with a
// replaced mesh inherit the constants and the shader variant.
// All functions run on the render thread. Without such a section there is
// no thread, hook or per-frame work.
namespace materials {
void configure(const Scripts &scripts,std::ostream &log);
// After each presented frame. `hidden` while every Mod is hidden.
void publish(const Scripts &scripts,bool hidden);
void on_frame();
void report(std::ostream &log);
}
}
