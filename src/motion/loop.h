#pragma once
#include "vmd.h"
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

// A motion of the game as it is seen while it plays, the stretch of it that
// repeats best, and the cut from one pose to another. Engine-free.
namespace ef::motion {

// Local poses over time. Everything that moves along is a track of its own:
// the body, and what the character holds or rides.
class Take {
public:
    void clear() {*this={};}
    // Joins at the next frame. Returns the number of the track.
    size_t add(size_t bones);
    // Opens a frame. A track without a `put` keeps its last pose in it.
    void frame(float time);
    void put(size_t track,std::span<const Transform> poses);
    size_t size() const {return moments.size();}
    size_t tracks() const {return all.size();}
    size_t bones(size_t track) const {return all[track].bones;}
    float first() const {return moments.empty()?0:moments.front();}
    float last() const {return moments.empty()?0:moments.back();}
    // When a track appeared.
    float since(size_t track) const {return all[track].joined<size()?moments[all[track].joined]:last();}
    std::span<const float> times() const {return moments;}
    // The poses of one frame, which the track has reached.
    std::span<const Transform> at(size_t track,size_t frame) const;
    bool reached(size_t track,size_t frame) const {return frame>=all[track].joined && frame<size();}
    // The pose at any time, held still beyond both ends.
    void sample(size_t track,float time,std::span<Transform> out) const;
private:
    struct Track {size_t bones{},joined{};std::vector<Transform> poses;};
    std::vector<float> moments;
    std::vector<Track> all;
};

struct Loop {float start{},end{},gap{};}; // seconds, and metres between the two poses
// Compares the joints of a body between moments: where they are, and where
// they are going.
class LoopFinder {
public:
    // `parents` leads from each bone of the track to an earlier one, or -1.
    LoopFinder(const Take &take,size_t track,std::span<const int> parents,std::span<const int> joints);
    // The mean distance of the joints. Their speed counts as the way they
    // make in a fifth of a second.
    float gap(size_t a,size_t b) const;
    // The best stretch within from..to that lasts at least `shortest`.
    std::optional<Loop> best(float from,float to,float shortest) const;
    // The best start for a cut at `end`.
    std::optional<Loop> back(float end,float from,float latest) const;
private:
    std::vector<float> times;
    std::vector<Vec3> place,speed; // by frame and joint
    size_t joints;
    size_t at(float time) const;
};

// Carries what differs at a cut, pose and speed, into the new motion and
// lets it fade. The new motion itself is not blended with anything, so it
// plays as it is once the time is over.
class Seam {
public:
    // All poses are those of the frame before the cut: what was shown, one
    // frame `shownStep` seconds earlier, and the same of the new motion.
    void begin(std::span<const Transform> shown,std::span<const Transform> shownBefore,float shownStep,
               std::span<const Transform> next,std::span<const Transform> nextBefore,float nextStep,float seconds);
    void clear() {parts.clear();}
    bool active() const {return !parts.empty();}
    // Moves on by a frame, then adds what is left to the new motion's pose.
    void step(float seconds);
    void apply(std::span<Transform> poses) const;
private:
    struct Part {Vec3 offset{},speed{},turn{},spin{};};
    std::vector<Part> parts;
    float time{},length{};
};

// A rotation as its axis times radians, the short way round, and back.
Vec3 turn_of(Quat q);
Quat turned(Vec3 turn);
}
