#pragma once
#include "retarget.h"

// Strands of bones that hang around the hips and that neither a motion nor
// the game's cloth moves. They swing out with the thighs and stay outside
// the legs, as a skirt would. Engine-free, in root space as retarget.h.
namespace ef::motion {
struct SkirtSettings {
    float gravity=.2f;    // how far strands of a leaning body turn to the vertical
    float follow=1.12f;   // degrees outwards per degree of a raised thigh
    float smoothing=.2f;  // what is left of the last pose after 1/60 s
    float radius=.95f;    // of the legs, as a factor
    bool operator==(const SkirtSettings &) const=default;
};

// Whether a plain name is one of the skeleton every character shares.
bool body_part(std::string_view name);

class Skirt {
public:
    using Strand=std::vector<int>; // bone indices from the hips down
    // The strands below the pelvis and the lowest spine bone. Without names
    // they have to form a ring, so tails, sashes and pouches do not count.
    // A name selects every strand that has it in one of its bones.
    static std::vector<Strand> find(std::span<const GameBone> bones,std::span<const std::string> names={});
    // Throws std::runtime_error for a body without legs.
    Skirt(std::span<const GameBone> bones,std::span<const Strand> strands);
    size_t strands() const {return parts.size();}
    // Appends the pose of every strand to the placements of the body, whose
    // bones stand at the given places. `down` is the pull of gravity.
    void solve(std::span<const Vec3> position,std::span<const Quat> rotation,Vec3 down,float dt,
               const SkirtSettings &settings,std::vector<Placement> &out);
    // How deep the strands of the last pose reach into the legs, in metres,
    // beyond what they already do in the bind pose and what the waist, which
    // no strand can move, brings along.
    float depth() const;
private:
    struct Capsule {Vec3 from{},to{};float start{},end{};};
    using Legs=std::array<Capsule,4>; // thigh and calf of each side
    struct Joint {
        int bone{};
        Vec3 place{},rest{},out{};   // bind place, direction, and outwards across it
        Quat turn{0,0,0,1};          // bind rotation
        Vec3 offset{};               // from the parent, in its axes
        float length{};
        std::array<float,4> sunk{};  // overlap with each capsule in the bind pose
        Vec3 eased{},now{};
        float lift{};                // degrees added to stay outside, let go slowly
    };
    struct Part {
        int carrier{};               // index into carriers
        Quat above{0,0,0,1};         // bind rotation of the parent
        Vec3 out{},axis{};           // away from the body, and the axis that lifts
        float share[2]{};            // of the left and the right thigh
        float azimuth{};
        std::vector<Joint> joints;
        bool raised{};
    };
    struct Carrier {int bone{};Vec3 place{};Quat turn{0,0,0,1};Legs legs{};};
    std::vector<Part> parts;         // by azimuth
    std::vector<Carrier> carriers;
    std::vector<Placement> held;     // bones between the body and the strands
    Legs stand{};                    // the legs in the bind pose
    std::array<std::array<int,3>,2> limbs{};
    float unit=1,measured=-1;
    bool started{};
    struct Overlap {float depth{},along{};};
    static Overlap overlap(const Capsule &c,Vec3 a,Vec3 b,float radius);
    std::array<float,4> stuck(const Legs &legs,Vec3 at) const;
    float worst(const Joint &j,const Legs &legs,Vec3 at,Vec3 direction,const std::array<float,4> &stuck) const;
    void measure(float radius);
    void clear(Part &part,const Legs &legs,const std::vector<Vec3> &from,float fall);
    void spread();
};
}
