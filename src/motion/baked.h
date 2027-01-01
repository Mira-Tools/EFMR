#pragma once
#include "retarget.h"
#include <cstddef>
#include <span>

// Performances that were fitted to a body of the game when they were
// converted (tools/migration/author). The poses are local transforms by bone
// name, so nothing is left to solve or retarget. Engine-free, in Unity axes.
namespace ef::motion {
inline constexpr size_t maxBakedBytes=size_t(512)<<20;

// One bone. What never changes is stored once.
struct BakedTrack {
    std::string name;
    bool turns{},moves{};       // the rotation, the position has every sample
    size_t rotation{},position{}; // offsets into the file
};
// The performance on one build. Files hold one for each that matters.
struct BakedBody {
    float from{};   // metres of leg from which on it is taken
    float leg{};    // of the skeleton it was made for, 0 when unknown
    double length{};
    bool loops{};   // starts over while the others go on
    uint32_t samples{}; // spread evenly over the length
    std::vector<BakedTrack> bones;
    // Controls of the game's faces by name, as morph tracks.
    Vmd face;
};
struct Baked {
    std::vector<std::byte> bytes;
    std::vector<BakedBody> bodies; // from the shortest leg up
    Track<CameraKey> camera;
    const BakedBody &fit(float leg) const;
};
// Throws std::runtime_error when anything in the file does not add up.
Baked parse_baked(std::vector<std::byte> bytes);
Baked read_baked(const std::filesystem::path &path);

// Hip to ankle in the bind pose, the mean of both sides. 0 without legs.
float leg_length(std::span<const GameBone> bones);

// Writes one baked body into one character. Keep the file alive.
class BakedPose {
    struct Drive {int bone{};const BakedTrack *track{};bool own{},top{};};
    const std::vector<std::byte> &bytes;
    const BakedBody &body;
    std::vector<GameBone> bones;
    std::vector<Vec3> localPosition;
    std::vector<Quat> localRotation;
    std::vector<int> order;    // per bone, the entry in drives or -1
    std::vector<Drive> drives;
    std::vector<char> held;    // above every driven bone, kept in the bind pose
    float ratio=1;
    std::vector<Vec3> position;
    std::vector<Quat> rotation;
public:
    // Throws std::runtime_error when no bone of the file is there.
    BakedPose(const Baked &file,const BakedBody &body,std::vector<GameBone> game);
    std::vector<std::string> unused; // tracks without a bone
    // Whether the file moves this bone, by its place in `game`.
    bool drives_bone(int bone) const {return order[size_t(bone)]>=0;}
    size_t size() const {return drives.size();}
    // As Retarget: what to write, parents first, and where that leaves
    // every bone in root space. Bones the file leaves out count as resting.
    void apply(double seconds,std::vector<Placement> &out,const Transform &stage={});
    std::span<const Vec3> positions() const {return position;}
    std::span<const Quat> rotations() const {return rotation;}
};
}
