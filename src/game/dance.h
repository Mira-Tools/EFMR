#pragma once
#include "dance_settings.h"
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <string>
#include <vector>

namespace ef {
class Scripts;
namespace dance {
// Plays MikuMikuDance motions on the player's characters (docs/motion.md).
// The game's animator keeps running. Its pose is replaced after it is
// evaluated and before cloth reads it, so cloth, weapons and the replaced
// meshes follow, and stopping leaves the character to its animator.
//
// configure, on_frame, report and the requests run on the render thread.
// The hooks and all writes run on the game's main thread.
// Without `reloaded` the scripts stay, and so does a performance with guests.
void configure(const std::filesystem::path &base,const Scripts &scripts,std::ostream &log,bool reloaded=true);
void on_frame();
void report(std::ostream &log);
// Render thread only. The key codes after claims.
const Settings &published_settings();

struct Listed {std::string id,name;uint32_t dancers{};bool camera{},music{};};
// Who dances, by number, and the prefab.
struct Placed {int number{};std::string name;bool standIn{};};
struct Status {
    enum Phase : uint8_t {Idle,Loading,Playing,Paused} phase{};
    int32_t current=-1; // index into the library
    double time{},length{};
    bool loop{};
    std::string problem; // why the last request did not play
    std::vector<Placed> cast;
    Places places{};
};
// Someone dances. Any thread, without a lock.
bool live();
// What scripts may follow: the time of the pose that was last written.
struct Stage {std::string id;double time{},length{};bool active{};};
Stage stage();
// The library as last read. `generation` changes when the indices do.
std::vector<Listed> library(uint32_t &generation);
Status status();
// Each connects to the game on first use and answers at once. The status
// tells what became of it. False when no such performance exists.
bool play(uint32_t index);
void stop();
void pause(bool paused);
void seek(double seconds);
void loop(bool on);
// Moves the stage (0) or a dancer. Saved after a moment. False out of range.
bool place(uint32_t dancer,const motion::Spot &spot);
}
}
