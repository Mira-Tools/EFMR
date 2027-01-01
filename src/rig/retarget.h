#pragma once
#include "pose_links.h"
#include <array>
#include <map>

// Carries the pose of the game's skeleton over to one of another shape. All of
// it happens on the matrices a draw reads, so nothing in the game moves.
namespace ef::rig {
// Three rows of a transform. Points are columns.
using Affine=std::array<float,12>;

// The tables come from a converter, parents before children, -1 for none.
struct SourceBone {
    // The bind pose of a bone with a matrix, which undoes the inverse bind the
    // game multiplied in. Without a matrix its rest pose against the parent.
    Affine pose;
    int32_t parent,matrix,reserved[2];
};
struct TargetNode {
    enum Mode : uint32_t {
        Rest,  // keeps its own rest pose
        Same,  // not changed, moves exactly like the source
        Limb,  // turns with the source, at its own length
        Hips,  // also travels with it, in proportion to the height
        Free   // also moves with it
    };
    // Rest poses against the parents, first the node's own, then its source's.
    std::array<float,3> position;
    float scale;
    std::array<float,4> rotation;
    std::array<float,3> sourcePosition;
    float sourceScale;
    std::array<float,4> sourceRotation;
    int32_t parent,source;
    uint32_t mode;
    float ratio;
};
struct TargetBone {
    Affine bind; // the mesh's own inverse bind
    int32_t node,reserved[3];
};
static_assert(sizeof(SourceBone)==64 && sizeof(TargetNode)==80 && sizeof(TargetBone)==64);

// The game's matrices turn mesh space, whose Z points up, into the space of
// the instance record. That is either the character's own, with Y up, or mesh
// space again. The record tells which by the axis that it turns upwards.
bool keeps_mesh_space(std::span<const unsigned char> record);

class Retarget {
    struct Source {Affine pose;int parent,matrix;};
    // `beside`: the parent follows the parent of this node's own source.
    struct Node {TargetNode rest;Affine turn;bool untouched,beside;};
    std::vector<Source> sources;
    std::vector<Node> nodes;
    struct Solved {
        uint64_t revision{};
        std::vector<Affine> nodes;
    };
    // Every mesh of a character asks for the same lane of the same pose.
    mutable std::map<std::pair<u32,u32>,Solved> cache;
    struct Shift {Affine value;bool known,valid;};
    mutable std::vector<Affine> world;
    mutable std::vector<Shift> shifts;
    mutable float hips{};
    bool shifted(int node,const std::vector<Affine> &placed) const;
public:
    struct Lane {
        std::span<const unsigned char> rows; // the merged palette of one lane
        float scale=1;                       // of the whole body, in the rows
        bool meshSpace{};
        u32 slot{},lane{};
        uint64_t revision{};                 // names the contents of both
    };
    // Checks the tables against a palette of that many bones.
    static std::shared_ptr<const Retarget> load(const View &sources,const View &nodes,u32 bones);
    size_t size() const {return nodes.size();}
    // Null for a palette that is too short. Nodes without all of their
    // matrices hold no usable pose.
    const std::vector<Affine> *solve(const Lane &lane) const;
    // How far the hips were from their rest pose in the last solved lane, in
    // metres. A wrong guess of the space shows here as about their height.
    float travel() const {return hips;}
    // Adds the palette bones whose matrices decide the pose of a node.
    void collect(int node,std::vector<bool> &bones) const;
};

// One mesh on the new skeleton.
class RetargetedMesh {
    std::shared_ptr<const Retarget> skeleton;
    std::vector<TargetBone> bones;
public:
    std::vector<bool> needs; // bones of the merged palette
    static std::shared_ptr<const RetargetedMesh> load(std::shared_ptr<const Retarget> skeleton,const View &binds,u32 palette);
    size_t bytes() const {return bones.size()*sizeof(Affine);}
    float travel() const {return skeleton->travel();}
    // Writes the matrices of one lane front to back, also into mapped memory.
    bool write(const Retarget::Lane &lane,std::span<unsigned char> out) const;
};

// What a late supplier has to do for a draw that waits for its matrices.
struct RetargetRecipe final : PoseRecipe {
    std::shared_ptr<const RetargetedMesh> mesh;
    size_t first{},span{}; // the slot in the supplier's palette, in bytes
    float scale=1;
    bool meshSpace{};
    u32 slot{};
    Retarget::Lane lane(std::span<const unsigned char> palette,uint64_t revision,u32 side) const;
    bool write(std::span<const unsigned char> palette,uint64_t revision,u32 side,
               std::span<unsigned char> out) const override {return mesh->write(lane(palette,revision,side),out);}
};
} // namespace ef::rig
