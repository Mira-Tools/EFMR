#pragma once
#include <filesystem>
#include <iosfwd>

// Gives single speakers another voice language, as efmr-voices.ini asks
// (docs/voices.md). Long recordings and story scenes follow it, with their
// length and the movement of the lips. Without the file there is no thread,
// hook or per-frame work.
namespace ef::voices {
// Render thread.
void configure(const std::filesystem::path &base,std::ostream &log);
void on_frame();
void report(std::ostream &log);
}
