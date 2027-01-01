#include "machine.h"
#include <cstring>

namespace ef::script {
namespace {
constexpr size_t implicitBytes=1536*16;
}

const rig::RetargetedMesh &Machine::retargeted_mesh(Id layout,u32 index) {
    auto &meshes=retargets[layout];
    auto it=meshes.find(index);
    if (it==meshes.end()) {
        const auto &declared=program.skeletons.at(layout);
        const auto d=declared.retargets.find(index);
        if (d==declared.retargets.end()) throw Fault{"unknown retarget"};
        // Meshes of one character name the same tables and share their work.
        auto &skeleton=retargetSkeletons[{d->second.sources,d->second.nodes,declared.bones}];
        if (!skeleton) skeleton=rig::Retarget::load(view(d->second.sources),view(d->second.nodes),declared.bones);
        it=meshes.emplace(index,RetargetState{rig::RetargetedMesh::load(skeleton,view(d->second.binds),declared.bones)}).first;
    }
    if (!it->second.mesh) throw Fault{"invalid retarget tables"};
    return *it->second.mesh;
}

// Replaces the palette of the last import by one for a mesh on a skeleton of
// its own. Brings in every component that the mesh depends on by itself.
void Machine::retarget_pose(u32 index) {
    if (!input || !out || !poseSlot || !palette || !rollingPose || poseRetargeted) throw Fault{"missing rolling pose to retarget"};
    const auto &mesh=retargeted_mesh(poseLayout,index);
    const auto &layout=program.skeletons.at(poseLayout);
    constexpr u32 lanes=3;
    if ((pose.mask()&lanes)!=lanes || !pose.scaled(lanes,poseScale)) throw KeepOriginal{};
    struct Missing {u32 lanes;rig::Ticket ticket;};
    std::vector<Missing> missing;
    for (u32 c=0;c<layout.parts.size();++c) {
        const auto &part=layout.parts[c];
        bool used=false;
        for (u32 i=0;i<part.bones && !used;++i) used=mesh.needs[part.offset+i];
        if (!used) continue;
        Missing need;
        need.ticket=pending_pose(c,lanes,need.lanes);
        if (need.lanes) missing.push_back(std::move(need));
    }

    const size_t span=mesh.bytes(),size=implicitBytes+2*span;
    auto recipe=std::make_shared<rig::RetargetRecipe>();
    recipe->mesh=retargets[poseLayout].at(index).mesh;
    recipe->first=pose.currentRow*16ull;
    recipe->span=layout.bones*48ull;
    recipe->scale=poseScale;
    recipe->slot=*poseSlot;
    const auto record=instance.read(poseSource);
    recipe->meshSpace=rig::keeps_mesh_space(record);
    const auto blank=[&] {
        auto data=std::make_shared<Data>();
        data->stride=16;
        data->bytes=std::make_shared<Bytes>(size);
        const auto rows=palette.read();
        if (rows.size()<implicitBytes) throw Fault{"short native palette"};
        std::memcpy(data->bytes->data(),rows.data(),implicitBytes);
        return View{std::move(data)};
    };
    if (missing.empty()) {
        const auto revision=rigs.at(poseLayout).revision(*poseSlot);
        auto &last=retargets[poseLayout].at(index).slots[*poseSlot];
        if (last.revision!=revision || !last.palette) {
            if (!last.palette) last.palette=blank();
            last.revision=0;
            recycle_palette(*last.palette.data,last.spare);
            auto target=last.palette.write();
            const auto rows=palette.read();
            for (u32 side=0;side<2;++side)
                if (!recipe->write(rows,revision,side,target.subspan(implicitBytes+side*span,span))) throw KeepOriginal{};
            last.palette.data->zeroFrom=size;
            last.revision=revision;
            ++program.stats.retargets;
            program.stats.retargetMeshSpace=recipe->meshSpace;
            program.stats.retargetTravel=mesh.travel();
        }
        palette=last.palette.record();
    } else {
        palette=blank();
        if (!out->poses) out->poses=std::make_shared<rig::PoseLinks>();
        for (const auto &need:missing)
            out->poses->waits.push_back({need.ticket,palette.data->bytes,0,implicitBytes,span,span,need.lanes,recipe});
        ++program.stats.retargets;
    }
    pose.currentRow=implicitBytes/16;
    pose.historyRow=u32(pose.currentRow+span/16);
    poseConfig={};
    poseRetargeted=true;
    // Both lanes lead to the new rows, even if this import brought one only.
    auto &config=skeleton_config();
    const u32 bases[]{pose.currentRow-3,pose.historyRow-3};
    if (std::memcmp(config.read().data()+80,bases,sizeof(bases)))
        std::memcpy(config.write().data()+80,bases,sizeof(bases));
}
} // namespace ef::script
