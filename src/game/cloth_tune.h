#pragma once
#include <filesystem>
#include <iosfwd>

// Changes numbers of the cloth on the player's squad, as efmr-cloth.ini
// asks (docs/cloth.md). The cloth itself is not rebuilt. The game's own
// numbers return when the setting goes, with F10 and when a character
// leaves the squad. Without the file there is no thread, hook or per-frame
// work.
namespace ef::cloth {
// Render thread.
void configure(const std::filesystem::path &base,std::ostream &log);
void on_frame();
void report(std::ostream &log);
}
