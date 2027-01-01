#pragma once
#include "motion/bone_rules.h"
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
// [NativeBoneRule...]: a bone of a model that gives way to another one.
struct EngineBoneRule {
    std::string source,section;
    std::string model; // as EngineNode::model
    motion::BoneRule rule;
    bool operator==(const EngineBoneRule &) const=default;
};
struct EngineBoneRuleValue {
    float strength{};
    bool active{};
    bool operator==(const EngineBoneRuleValue &) const=default;
};
// [NativeEngineMaterial...]: values of one of the game's own materials, for
// what its shader offers but no draw can change.
struct EngineMaterial {
    struct Property {
        enum Kind : uint8_t { Float, Color, Vector, Keyword, Pass, Queue } kind{};
        std::string name;
        unsigned components() const {return kind==Color || kind==Vector?4:1;}
        // Off and on.
        bool switches() const {return kind==Keyword || kind==Pass;}
        bool operator==(const Property &) const=default;
    };
    std::string source,section;
    // Names of the meshes whose renderers are meant, such as the levels of
    // one part.
    std::vector<std::string> meshes;
    unsigned slot{};
    std::vector<Property> properties;
    bool operator==(const EngineMaterial &) const=default;
};
struct EngineMaterialValue {
    bool active{};
    // One entry per property. Single values use the first component.
    std::vector<std::array<float,4>> values;
    bool operator==(const EngineMaterialValue &) const=default;
};
// [NativeEffect...]: one of the game's own effects on a bone.
struct EngineEffect {
    std::string source,section;
    std::string effect;     // name of its prefab, as the game's data has it
    // The prefab of the character, without "(Clone)". Empty for the one in
    // control. The bone goes by its plain name, empty for the root.
    std::string model,bone;
    bool rotation=true;     // turns with the bone
    bool repeat{};          // starts again when it ran to its end
    bool operator==(const EngineEffect &) const=default;
};
struct EngineEffectValue {
    bool active{};
    std::array<float,3> offset{}; // metres, in the space of the bone
    bool operator==(const EngineEffectValue &) const=default;
};
struct EngineState {
    std::vector<EngineNode> nodes;
    std::vector<EngineNodeValue> nodeValues;
    uint64_t nodeRevision{};
    std::vector<EngineBoneRule> boneRules;
    std::vector<EngineBoneRuleValue> boneRuleValues;
    uint64_t boneRuleRevision{};
    std::vector<EngineMaterial> materials;
    std::vector<EngineMaterialValue> materialValues;
    uint64_t materialRevision{};
    std::vector<EngineEffect> effects;
    std::vector<EngineEffectValue> effectValues;
    uint64_t effectRevision{};
};
}
