#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Script sections that act on live objects of the game rather than on draws.
// The rules are fixed for a script generation. Their values are evaluated
// once per presented frame and carry a revision, so a frame that changes
// nothing hands nothing to the game's main thread.
namespace ef {
// [NativeNode...]: moves a node of a model, or whatever hangs on an anchor.
struct EngineNode {
    // The declaring file and section, for the log.
    std::string source,section;
    // Name of the model's prefab, without "(Clone)".
    std::string model;
    // Names from the model's root down, separated by '/'.
    std::string path;
    // The prop's own name. Empty accepts the only active child of the anchor.
    std::string child;
    bool prop{};
    // Metres. A larger displacement is a mistake, not a fitting.
    float limit() const {return prop?2.f:0.2f;}
    bool operator==(const EngineNode &) const=default;
};
struct EngineNodeValue {
    std::array<float,3> offset{};
    std::array<float,4> rotation{0,0,0,1};
    bool active{};
    bool operator==(const EngineNodeValue &) const=default;
};
struct EngineState {
    std::vector<EngineNode> nodes;
    std::vector<EngineNodeValue> nodeValues;
    uint64_t nodeRevision{};
};
}
