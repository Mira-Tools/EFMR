#include "face.h"
#include <algorithm>
#include <unordered_map>

namespace ef::face {
using namespace il2cpp;
using motion::FaceBone;
namespace {
// The game's working copy of one face bone, and a NativeArray of them.
struct PosedBone {FaceBone pose;bool dirty;};
static_assert(sizeof(PosedBone)==40);
struct PosedBones {const PosedBone *data;int32_t count;};
template<class T> T at(const void *object,size_t offset) {
    T value;
    std::memcpy(&value,static_cast<const char *>(object)+offset,sizeof(value));
    return value;
}
template<class T> void put_at(void *array,size_t index,const T &value) {
    if (array) std::memcpy(static_cast<char *>(array)+index*sizeof(T),&value,sizeof(T));
}
constexpr size_t nameBytes=600;
}

void Engine::bind(engine::Binder &b) {
    // Collected apart from what the other modules lack.
    missing.clear();
    const auto needed=b.missing;
    b.missing=&missing;
    const auto entity=b.type("Beyond.Gameplay.Core","Entity"),component=b.type("Beyond.Gameplay.View","SkeletalMorphComponent");
    const auto core=b.type("Beyond.Gameplay.Core","SkeletalMorphCore"),data=b.type("Beyond.Gameplay.Core","SkeletalMorphAvatarData");
    const auto mapping=b.type("Beyond.Gameplay.Core","SkeletalMorphMappingData"),bone=b.type("Beyond.Gameplay.Core","SkeletalMorphBoneData");
    const auto transforms=b.type("UnityEngine","Transform");
    b.call(morphs,entity,"get_skMorphCom",Class,{});
    b.call(complete,core,"CompleteJob",Void,{});
    b.call(inited,core,"get_IsInited",Boolean,{});
    b.call(boneIndex,core,"_FromAvatarBoneIDToRuntimeIdx",Int32,{{Int32}});
    b.call(pauseBlink,core,"SetAutoBlinkPause",Void,{{Boolean},{Boolean}});
    b.call(hash,b.type("UnityEngine","Animator"),"StringToHash",Int32,{{String}},true);
    b.call(getLocal,transforms,"GetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(setLocal,transforms,"SetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(getScale,transforms,"get_localScale_Injected",Void,{{ValueType}});
    b.call(setScale,transforms,"set_localScale_Injected",Void,{{ValueType}});
    updateInfo=core?find(b.api,core,"Update",Void,{{Float}}):nullptr;
    if (!updateInfo) b.lack("SkeletalMorphCore.Update");
    coreAt=b.offset(component,"m_core");
    dataAt=b.offset(core,"morphData");
    transformsAt=b.offset(core,"m_allBonesTransforms");
    poseAt=b.offset(core,"m_allBonePose");
    blinkAt=b.offset(core,"m_pauseEmotionAutoBlink");
    baseAt=b.offset(data,"basePoseConfig");
    mappingsAt=b.offset(data,"morphMappingCfgs");
    namesAt=b.offset(data,"morphMappingNames");
    mappingHashAt=b.offset(mapping,"nameHash");
    mappingBonesAt=b.offset(mapping,"bones");
    boneHashAt=b.offset(bone,"boneNameHash");
    boneIdAt=b.offset(bone,"boneID");
    positionAt=b.offset(bone,"position");
    rotationAt=b.offset(bone,"rotation");
    scaleAt=b.offset(bone,"scale");
    // Without the animator's buffer the transforms alone are written.
    std::string buffered;
    b.missing=b.optional?b.optional:&buffered;
    const auto buffer=b.type("UnityEngine","AnimationTransformRWBufferHandle");
    bufferAt=b.offset(core,"m_allBonesTransformRWBufferHandle");
    // Fields of a struct are reported as if it were boxed.
    const auto inner=[&](const char *name) {
        const auto offset=b.offset(buffer,name);
        return offset==SIZE_MAX?offset:offset-2*sizeof(void *);
    };
    countAt=inner("count");
    indicesAt=inner("validTransformIndexsPtr");
    positionsAt=inner("localPositionsPtr");
    rotationsAt=inner("localRotationsPtr");
    scalesAt=inner("localScalesPtr");
    for (const auto offset:{countAt,indicesAt,positionsAt,rotationsAt,scalesAt}) if (offset==SIZE_MAX) bufferAt=SIZE_MAX;
    b.missing=needed;
}

bool Engine::capture(const engine::Live &live,Object entity,const motion::Vmd &face,const motion::Vmd &body,Rig &out,std::string &note) const {
    release(live,out);
    const auto refuse=[&](const char *why) {
        note=std::string("face unavailable: ")+why;
        release(live,out);
        return false;
    };
    out.component=morphs(entity);
    out.core=out.component?engine::field(out.component,coreAt):nullptr;
    if (!out.core || !inited(out.core)) return refuse("no face rig");
    const auto data=engine::field(out.core,dataAt),transforms=engine::field(out.core,transformsAt);
    const auto mappings=data?engine::field(data,mappingsAt):nullptr;
    if (!mappings || !transforms) return refuse("no controls");
    const auto keep=[&](Object o) {out.handles.push_back(live.keep(o,false));};
    keep(out.component);keep(out.core);
    const auto read=[&](Object bone) {
        return FaceBone{at<camera::Vec3>(bone,positionAt),at<camera::Vec3>(bone,rotationAt),at<camera::Vec3>(bone,scaleAt)};
    };
    struct Stand {int32_t name{};FaceBone pose;int bone=-1;};
    std::unordered_map<int32_t,Stand> stands; // by bone ID
    const auto bases=engine::field(data,baseAt);
    for (size_t i=0;i<engine::length(bases);++i) if (const auto bone=engine::elements<Object>(bases)[i])
        stands.emplace(at<int32_t>(bone,boneIdAt),Stand{at<int32_t>(bone,boneHashAt),read(bone)});
    std::unordered_map<int32_t,std::string> named;
    const auto names=engine::field(data,namesAt);
    for (size_t i=0;i<engine::length(names);++i) if (const auto text=engine::elements<Object>(names)[i]) named.emplace(hash(text),live.text(text));

    const auto known=PosedBones{at<PosedBones>(out.core,poseAt)}.count;
    const auto of=[&](Object bone) {
        const auto id=at<int32_t>(bone,boneIdAt);
        const auto it=stands.find(id);
        if (it==stands.end() || it->second.name!=at<int32_t>(bone,boneHashAt)) return -1;
        auto &stand=it->second;
        if (stand.bone>=0) return stand.bone;
        const auto index=boneIndex(out.core,id);
        if (index<0 || index>=known || size_t(index)>=engine::length(transforms)) return -1;
        const auto transform=engine::elements<Object>(transforms)[index];
        if (!live.alive(transform)) return -1;
        keep(transform);
        out.bones.push_back({transform,index});
        out.base.push_back(stand.pose);
        return stand.bone=int(out.bones.size())-1;
    };
    std::vector<std::string> usable;
    for (size_t i=0;i<engine::length(mappings);++i) {
        const auto mapping=engine::elements<Object>(mappings)[i];
        const auto it=mapping?named.find(at<int32_t>(mapping,mappingHashAt)):named.end();
        if (it==named.end()) continue;
        motion::FaceControl control{it->second};
        const auto parts=engine::field(mapping,mappingBonesAt);
        for (size_t p=0;p<engine::length(parts);++p) if (const auto part=engine::elements<Object>(parts)[p]) {
            const auto delta=read(part);
            const int bone=motion::hides(delta)?-1:of(part);
            if (bone<0) continue;
            control.bones.push_back({bone,delta});
            out.bones[size_t(bone)].scaled|=dot(delta.scale,delta.scale)>0;
        }
        if (control.bones.empty()) continue;
        usable.push_back(control.name);
        out.controls.push_back(std::move(control));
    }
    out.expression.emplace(face,body,out.controls);
    const auto &e=*out.expression;
    note="face controls="+std::to_string(usable.size())+"/"+std::to_string(engine::length(mappings))+
        " matched="+motion::listed(e.matched,nameBytes)+" unmatched="+motion::listed(e.unmatched,nameBytes);
    // Whoever extends the table needs the names of this character.
    if (!e.unmatched.empty()) note+=" available="+motion::listed(usable,2*nameBytes);
    if (e.empty()) {release(live,out);return false;}

    if (bufferAt!=SIZE_MAX) {
        const auto *buffer=static_cast<char *>(out.core)+bufferAt;
        const auto count=at<uint16_t>(buffer,countAt);
        const auto *indices=at<const uint16_t *>(buffer,indicesAt);
        for (int slot=0;indices && slot<count;++slot)
            for (auto &bone:out.bones) if (bone.index==indices[slot]) bone.slot=slot;
    }
    out.blinkPaused=at<bool>(out.core,blinkAt);
    return true;
}
void Engine::release(const engine::Live &live,Rig &rig) const {
    for (const auto h:rig.handles) live.api.gchandle_free(h);
    rig={};
}
// The game builds a new core when the character changes its model.
bool Engine::current(const Rig &rig) const {
    return rig.core && engine::field(rig.component,coreAt)==rig.core && inited(rig.core);
}

void Engine::hold_blink(Rig &rig) const {
    if (!rig.expression->blinks || !current(rig)) return;
    pauseBlink(rig.core,true,!rig.blinkHeld);
    rig.blinkHeld=true;
}

void Engine::put(const engine::Live &live,Rig &rig,size_t i,const FaceBone &value,bool buffered) const {
    const auto &bone=rig.bones[i];
    if (!live.alive(bone.transform)) return;
    const auto turn=motion::face_rotation(value.rotation);
    setLocal(bone.transform,value.position,turn);
    if (bone.scaled) {
        auto scale=value.scale;
        setScale(bone.transform,&scale.x);
    }
    if (!buffered || bone.slot<0) return;
    // The game may leave the face to the animator, which writes the
    // transforms later from this buffer.
    const auto *buffer=static_cast<char *>(rig.core)+bufferAt;
    const auto *indices=at<const uint16_t *>(buffer,indicesAt);
    const auto slot=size_t(bone.slot);
    if (slot>=at<uint16_t>(buffer,countAt) || !indices || indices[slot]!=bone.index) return;
    put_at(at<void *>(buffer,positionsAt),slot,value.position);
    put_at(at<void *>(buffer,rotationsAt),slot,turn);
    put_at(at<void *>(buffer,scalesAt),slot,value.scale);
}

void Engine::write(const engine::Live &live,Rig &rig,double frame,float weight) const {
    if (!current(rig)) return;
    // The game poses the face in jobs. Its result is read, not the
    // transforms, which may still show what was written here before.
    complete(rig.core);
    const auto posed=at<PosedBones>(rig.core,poseAt);
    if (!posed.data) return;
    rig.expression->evaluate(frame,rig.weights);
    for (auto &w:rig.weights) w*=weight;
    rig.game.resize(rig.bones.size());
    for (size_t i=0;i<rig.bones.size();++i) {
        // The job that fills the animator's buffer leaves its input in the
        // order of the buffer.
        const auto &bone=rig.bones[i];
        const auto index=bone.slot<0?bone.index:bone.slot;
        rig.game[i]=index<posed.count?posed.data[index].pose:rig.base[i];
    }
    motion::compose(rig.controls,rig.weights,rig.base,rig.game,rig.want,rig.share);
    for (size_t i=0;i<rig.bones.size();++i) {
        auto &bone=rig.bones[i];
        const bool ours=rig.share[i]>0;
        if (!ours && !bone.valid) continue;
        bone.game=rig.game[i];
        bone.written=rig.want[i];
        put(live,rig,i,bone.written,true);
        bone.valid=ours;
    }
}

void Engine::restore(const engine::Live &live,Rig &rig) const {
    if (!current(rig)) return;
    for (size_t i=0;i<rig.bones.size();++i) {
        auto &bone=rig.bones[i];
        if (!bone.valid || !live.alive(bone.transform)) continue;
        bone.valid=false;
        camera::Vec3 position,scale{};
        camera::Quat rotation;
        getLocal(bone.transform,&position,&rotation);
        if (bone.scaled) getScale(bone.transform,&scale.x);
        if (camera::same_position(position,bone.written.position) &&
            camera::same_rotation(rotation,motion::face_rotation(bone.written.rotation)) &&
            (!bone.scaled || camera::same_position(scale,bone.written.scale))) put(live,rig,i,bone.game,false);
    }
    if (rig.blinkHeld) pauseBlink(rig.core,rig.blinkPaused,false);
    rig.blinkHeld=false;
}
}
