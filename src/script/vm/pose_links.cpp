#include "machine.h"
#include <cmath>
#include <cstring>

namespace ef::script {
float Machine::pose_pass() {
    if (!input || !input->posePass) return 0;
    // Script numbers are floats. Compact only the pass keys requested
    // this frame and never round or truncate a recording serial.
    if (auto it=posePasses.find(input->posePass);it!=posePasses.end()) return float(it->second);
    if (posePasses.size()>=1u<<24) return 0;
    const auto id=u32(posePasses.size()+1);
    posePasses.emplace(input->posePass,id);
    return float(id);
}

Machine::PoseKey Machine::pose_key(u32 component) const {
    auto pool=identities.find(poseLayout);
    auto generation=pool==identities.end()?0:pool->second.generations[*poseSlot];
    return {poseLayout,*poseSlot,generation,component,poseScale};
}

void Machine::require_pose(Id part,Id mask,bool keep) {
    if (!input || !out || !poseSlot || !palette || poseRetargeted) throw Fault{"missing pose for dependency"};
    auto index=[&](Id id) {
        const auto x=eval(id);
        if (std::signbit(x) || !(x<4294967296.f && std::trunc(x)==x))
            throw Fault{"invalid pose dependency selector"};
        return u32(x);
    };
    const auto &layout=program.skeletons.at(poseLayout);
    const u32 component=index(part);
    const u32 allowed=rollingPose?3:1;
    const u32 required=mask?index(mask):allowed;
    if (component>=layout.parts.size() || !required || (required&~allowed))
        throw Fault{"invalid pose dependency range"};
    if ((pose.mask()&required)!=required || !pose.scaled(required,poseScale)) {
        if (keep) return;
        throw KeepOriginal{};
    }
    // Poses of another scale cannot be mixed in. The last one stays.
    if (const auto chosen=rigs.at(poseLayout).selected(frameNo,*poseSlot,component);
        keep && !chosen.scaled(required&chosen.mask(),poseScale)) return;
    u32 missing{};
    const auto token=pending_pose(component,required,missing);
    if (rollingPose) {
        // Two LODs can deliver the lanes separately. The last input still
        // has an implicit offset for the other, already valid lane.
        auto &config=skeleton_config();
        const u32 bases[]{pose.currentRow-3,pose.historyRow-3};
        for (u32 side=0;side<2;++side) if (required&(1u<<side)) {
            const size_t at=80+4*side;
            if (std::memcmp(config.read().data()+at,bases+side,sizeof(u32)))
                std::memcpy(config.write().data()+at,bases+side,sizeof(u32));
        }
    }
    if (!missing) return;

    auto &target=rollingPose?palette:skeleton_config();
    const auto &source=layout.parts[component];
    const size_t span=layout.bones*48ull;
    const size_t start=pose.currentRow*16ull+source.offset*48ull;
    const size_t dest=rollingPose?start:64+source.offset*48ull;
    if (!out->poses) out->poses=std::make_shared<rig::PoseLinks>();
    out->poses->waits.push_back({token,target.data->bytes,start,dest,span,source.bones*48ull,missing,{},keep});
    // A prop that hangs from the late component arrives with it, in rows of
    // its own. propBones belongs to this layout, whose import came last.
    if (layout.props.empty()) return;
    const auto holds=[&](const rig::PropTrack::Pose &at) {return at.bone>=source.offset && at.bone-source.offset<source.bones;};
    for (const auto &prop:propBones) {
        const u32 lanes=missing&((holds(prop.now)?1u:0u)|(holds(prop.before)?2u:0u));
        if (lanes) out->poses->waits.push_back({token,target.data->bytes,pose.currentRow*16ull+prop.bone*48ull,
            rollingPose?pose.currentRow*16ull+prop.bone*48ull:64+prop.bone*48ull,span,48,lanes,{},keep});
    }
}

// The lanes that this component still has to deliver in this frame, and the
// ticket that its import will carry.
rig::Ticket Machine::pending_pose(u32 component,u32 required,u32 &missing) {
    const auto selected=rigs.at(poseLayout).selected(frameNo,*poseSlot,component);
    if (!selected.scaled(required&selected.mask(),poseScale)) throw KeepOriginal{};
    missing=required&~selected.mask();
    if (!missing) return {};
    auto &pending=waiting[pose_key(component)];
    auto token=pending.lock();
    if (!token) pending=token=std::make_shared<rig::PoseTicket>();
    return token;
}

void Machine::publish_pose(u32 component,const rig::Skeleton &rig) {
    auto it=waiting.find(pose_key(component));
    if (it==waiting.end()) return;
    // Only this import can satisfy a pending lane. A reused pose could
    // have arrived through a different recording or render pass.
    if (auto token=it->second.lock()) {
        if (!out->poses) out->poses=std::make_shared<rig::PoseLinks>();
        out->poses->arrivals.push_back({token,rig.record(),pose.written,rig.revision(*poseSlot)});
    } else waiting.erase(it);
}
} // namespace ef::script
