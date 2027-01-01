#pragma once
#include "library.h"
#include "stage.h"

// Who dances which part. Engine-free.
namespace ef::motion {
// Those who are not in the squad and come only for the dance.
inline constexpr size_t maxStandIns=4;
struct Role {
    int number=1;          // as places and contacts count dancers
    size_t part{};         // of the performance
    int member=-1;         // index into the squad without the leader
    std::string standIn;   // the prefab to bring in when the squad lacks it
    bool beside{};         // dances on a spot of its own in the row beside the leader
};
// Models of the world are named after the character.
std::string prefab_of(std::string_view character);
// `squad` are the prefabs of the other members by slot. Characters take the
// numbers they are named for, the rest of the squad fills the parts that are
// left. With `shared` everyone dances a solo. Names that cannot come are added
// to `left`. The leader is always the first role.
std::vector<Role> choose_cast(size_t parts,const std::array<std::string,maxCast> &characters,std::span<const std::string> squad,
                              bool shared,bool standIns,std::vector<std::string> &left);
// The k-th place of the row: right, left, further right and so on.
inline Spot beside(size_t k) {return {1.2f*float(k/2+1)*(k%2?-1.f:1.f),0,0,0};}
// The nearest free point around one that keeps its distance from others.
// Two of the same character are told apart by where they stand, and at 30
// frames per second a new one is taken for its neighbour within 1.6 m.
inline constexpr float apart=1.75f;
Vec3 clear_of(Vec3 at,std::span<const Vec3> others,float distance=apart);
}
