#pragma once
#include <cstdint>
#include <iosfwd>
#include <span>
#include <string>
#include <vector>

// Hides chosen parts of the game's interface, such as the map alone. A layer
// is a canvas or one of the groups right below a root canvas. It is hidden
// through the opacity of a CanvasGroup, so its objects stay active and the
// game's logic and input go on.
//
// All functions run on the render thread. Nothing connects to the game, and
// nothing runs per frame, before the first request.
namespace ef::layers {
struct Layer {
    // Belongs to this object as long as it lives and is never used again.
    uint32_t id{},parent{}; // parent is zero for a canvas of its own
    std::string name;
    int32_t order{};
    // world: the canvas hangs in the scene, as name plates do.
    bool canvas{},world{},hidden{};
    bool operator==(const Layer &) const=default;
};
struct Listing {
    enum State : uint8_t {Connecting,Unavailable,Ready} state{};
    bool complete=true;
    std::vector<Layer> layers;
};
// Asks the game for its layers and returns the number of the answer. Zero
// while the game cannot answer; the listing tells why.
uint32_t ask();
bool answered(uint32_t number);
Listing listing();
// Applies to layers of the last listing. False if one of them is not in it.
bool set(std::span<const uint32_t> ids,bool hidden);
void show_all();
void on_frame();
void report(std::ostream &log);
}
