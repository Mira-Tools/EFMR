#pragma once
#include <iosfwd>

namespace ef {
struct NativeOptions;
// Shows the game's own ink versions of a weapon and of the two
// administrators, on this computer only. The game asks its tables for the
// path of a prefab. Where the path is one of three known ones, the ink
// version is returned instead, and the game loads, pools and releases it as
// it would any other. Accounts, inventory, unlocks and network data are
// neither read nor written. Whatever is missing keeps the original.
// All functions run on the render thread.
namespace ink {
void configure(const NativeOptions &options,std::ostream &log);
void on_frame();
void report(std::ostream &log);
}
}
