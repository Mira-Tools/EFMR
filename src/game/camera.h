#pragma once
#include <filesystem>
#include <iosfwd>

namespace ef {
class Scripts;
namespace camera {
struct Pose;
struct Settings;
// Render thread only. The selected names and key codes after claims.
const Settings &published_settings();
// Free camera: while on, the game's own controls (keys, mouse, wheel, pad)
// fly the main camera instead of the character, in the engine itself, so
// culling, history matrices and motion vectors follow the new view.
// configure, on_frame and report run on the render thread; the hooks and
// all camera writes run on the game's main thread.
void configure(const std::filesystem::path &base,const Scripts &scripts,std::ostream &log);
void on_frame();
void report(std::ostream &log);
// Main thread only. A view from another module for the following frames,
// null to give it up. The free camera and the game's own scenes go first.
// The first call connects the module, whatever efmr-camera.ini says.
void stage(const Pose *pose);
// Any thread. The free camera has stopped the game's time for a picture.
bool frozen() noexcept;
}
}
