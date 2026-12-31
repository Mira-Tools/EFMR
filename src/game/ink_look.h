#pragma once
#include <iosfwd>

namespace ef {
struct NativeOptions;
// Shows the game's own ink versions of a weapon, of the two administrators
// and of the effects of the female one, on this computer only. The game asks
// its tables for the path of a prefab or the name of an effect. Where that is
// a known one, the ink version is returned instead, and the game loads, pools
// and releases it as it would any other. Menu characters have no ink prefab
// and get its materials (ink_interface.h). Accounts, inventory, unlocks and
// network data are neither read nor written. Whatever is missing keeps the
// original.
// All functions run on the render thread.
namespace ink {
void configure(const NativeOptions &options,std::ostream &log);
void on_frame();
void report(std::ostream &log);
}
}
