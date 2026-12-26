#pragma once
#include <iosfwd>

namespace ef::lod {
// Pin character, NPC, enemy and weapon LODs in the game. Reconcile
// character renderers which the game submits outside a single LOD group.
// configure and report run on the render thread; the hooks run on the
// game's main thread.
void configure(bool enabled,std::ostream &log);
void on_frame();
void report(std::ostream &log);
}
