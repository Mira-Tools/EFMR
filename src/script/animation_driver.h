#pragma once
#include "symbols.h"

namespace ef::script {
struct AnimationDriver {
    enum Playback { Loop, Once, Release } playback=Loop;
    enum Wave { Sawtooth, Pingpong, Sine, Jitter, Step } wave=Sawtooth;
    double duration{};
    Id phase{},value{},finished{},playing{},baseline{};
    float low{},high=1;
};

// Sample one scalar channel, or publish weights for adjacent sparse delta
// frames. A neutral frame has no output because its displacement is zero.
struct AnimationCurve {
    struct Point {float coordinate{},value{};Id weight{};};
    std::vector<Point> points;
    Id source{},target{},available{};
    float neutral{};
};
struct Program;
void publish_animation(Program &program,size_t index);
void sample_curves(Program &program);
} // namespace ef::script
