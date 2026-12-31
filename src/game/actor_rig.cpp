#include "actor_rig.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace ef::actor {
using namespace il2cpp;
using namespace camera;
namespace {
// Column major, as UnityEngine.Matrix4x4.
struct Matrix {
    float m[16];
    Vec3 column(int i) const {return {m[i*4],m[i*4+1],m[i*4+2]};}
};
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
Quat from_axes(Vec3 x,Vec3 y,Vec3 z) {
    const float t=x.x+y.y+z.z;
    if (t>0) {
        const float s=std::sqrt(t+1)*2;
        return normalize({(y.z-z.y)/s,(z.x-x.z)/s,(x.y-y.x)/s,s/4});
    }
    if (x.x>y.y && x.x>z.z) {
        const float s=std::sqrt(1+x.x-y.y-z.z)*2;
        return normalize({s/4,(y.x+x.y)/s,(z.x+x.z)/s,(y.z-z.y)/s});
    }
    if (y.y>z.z) {
        const float s=std::sqrt(1+y.y-x.x-z.z)*2;
        return normalize({(y.x+x.y)/s,s/4,(z.y+y.z)/s,(z.x-x.z)/s});
    }
    const float s=std::sqrt(1+z.z-x.x-y.y)*2;
    return normalize({(z.x+x.z)/s,(z.y+y.z)/s,s/4,(x.y-y.x)/s});
}
// Where a bone stood in the mesh's space when the mesh was bound. The bind
// matrix leads from the mesh to the bone.
std::optional<motion::Transform> stood(const Matrix &bind) {
    auto x=bind.column(0),y=bind.column(1),z=bind.column(2);
    const auto t=bind.column(3);
    const float det=dot(x,cross(y,z));
    if (!std::isfinite(det) || std::abs(det)<1e-12f) return {};
    // The rows of the inverse, then its columns.
    const auto a=cross(y,z)*(1/det),b=cross(z,x)*(1/det),c=cross(x,y)*(1/det);
    x={a.x,b.x,c.x};
    y={a.y,b.y,c.y};
    z={a.z,b.z,c.z};
    const Vec3 at{-dot(a,t),-dot(b,t),-dot(c,t)};
    const float lx=length(x),ly=length(y),lz=length(z);
    if (!(lx>1e-6f && ly>1e-6f && lz>1e-6f)) return {};
    x=x*(1/lx);y=y*(1/ly);
    // Mirrored bones have no rotation. Take the closest proper one.
    z=cross(x,y);
    return motion::Transform{at,from_axes(x,y,z)};
}
bool body_bone(std::string_view name) {
    std::string plain;
    for (const char c:name) if (c!=' ' && c!='_') plain+=c>='A' && c<='Z'?char(c+32):c;
    return plain.starts_with("bip001") || plain.find("twist")!=plain.npos;
}
constexpr size_t maxTransforms=4096;
}

void Engine::bind(Binder &b) {
    const auto game=b.type("Beyond.Gameplay","GameInstance"),gamePlayer=b.type("Beyond.Gameplay","GamePlayer");
    const auto controller=b.type("Beyond.Gameplay.Core","PlayerController"),squadClass=b.type("Beyond.Gameplay.Core","SquadManager");
    const auto entity=b.type("Beyond.Gameplay.Core","Entity"),mover=b.type("Beyond.Gameplay.Core","MovementComponent");
    const auto animated=b.type("Beyond.Gameplay.View","ComplexAnimatorComponent");
    const auto component=b.type("UnityEngine","Component"),objects=b.type("UnityEngine","GameObject");
    const auto unity=b.type("UnityEngine","Object"),transforms=b.type("UnityEngine","Transform");
    const auto skin=b.type("UnityEngine","SkinnedMeshRenderer"),mesh=b.type("UnityEngine","Mesh");
    const auto renderer=b.type("UnityEngine","Renderer");
    b.need(player,game,"GameInstance","get_player",Class,{},true);
    b.need(mainCharacter,controller,"PlayerController","GetMainCharacter",Class,{},true);
    b.need(squadLoading,squadClass,"SquadManager","get_isSquadLoading",Boolean,{});
    b.need(slotCount,squadClass,"SquadManager","get_slotCount",Int32,{});
    b.need(member,squadClass,"SquadManager","GetMemberBySlot",Class,{integer});
    squad=b.offset(gamePlayer,"GamePlayer","squadManager",b.missing);
    b.need(released,entity,"Entity","get_markReleased",Boolean,{});
    b.need(animation,entity,"Entity","get_animatorCom",Class,{});
    b.want(movement,entity,"Entity","get_movementComponent",Class,{});
    b.want(moving,mover,"MovementComponent","get_isMoving",Boolean,{});
    b.want(inAir,mover,"MovementComponent","get_isInAir",Boolean,{});
    b.want(climbing,mover,"MovementComponent","get_isClimbing",Boolean,{});
    animatorAt=b.offset(animated,"ComplexAnimatorComponent","m_animator",b.missing);
    b.need(transform,component,"Component","get_transform",Class,{});
    b.need(gameObject,component,"Component","get_gameObject",Class,{});
    b.need(active,objects,"GameObject","get_activeInHierarchy",Boolean,{});
    b.need(componentIn,objects,"GameObject","GetComponentInChildren",Class,{{Class},{Boolean}});
    b.need(componentsIn,objects,"GameObject","GetComponentsInChildren",29,{{Class},{Boolean}});
    b.need(name,unity,"Object","get_name",String,{});
    b.need(childCount,transforms,"Transform","get_childCount",Int32,{});
    b.need(child,transforms,"Transform","GetChild",Class,{integer});
    b.need(getPose,transforms,"Transform","GetPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.need(getLocal,transforms,"Transform","GetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.need(setLocal,transforms,"Transform","SetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.need(scale,transforms,"Transform","get_lossyScale_Injected",Void,{{ValueType}});
    b.need(smrBones,skin,"SkinnedMeshRenderer","get_bones",29,{});
    b.need(sharedMesh,skin,"SkinnedMeshRenderer","get_sharedMesh",Class,{});
    b.need(bindposes,mesh,"Mesh","get_bindposes",29,{});
    b.want(getBounds,renderer,"Renderer","get_localBounds_Injected",Void,{{ValueType}});
    b.want(setBounds,renderer,"Renderer","set_localBounds_Injected",Void,{{ValueType}});
    // Without the solver class the character has no foot placement to stop.
    solverType=b.type_object(b.type("RootMotion.FinalIK","BipedIK"));
    skinType=b.type_object(skin);
    if (!skinType) Binder::add(b.missing,"SkinnedMeshRenderer type object");
}
std::string Engine::text(const Binder &b,Object string) const {
    if (!string) return {};
    const int length=b.api.string_length(string);
    const auto chars=b.api.string_chars(string);
    std::string out;
    // Bone names are ASCII. Anything else cannot match one.
    for (int i=0;i<length;++i) out+=chars[i]<0x80?char(chars[i]):'?';
    return out;
}
bool Engine::members(const Binder &,std::array<Object,4> &out) const {
    out={};
    const auto owner=player();
    const auto manager=owner?Binder::field(owner,squad):nullptr;
    if (!manager || squadLoading(manager)) return false;
    const auto count=std::min(slotCount(manager),int32_t(out.size()));
    for (int32_t i=0;i<count;++i) out[size_t(i)]=member(manager,i);
    return true;
}
bool Engine::capture(const Binder &b,Object entity,Rig &out,std::string &problem) const {
    const auto refuse=[&](const char *why) {
        problem=why;
        release(b,out);
        return false;
    };
    release(b,out);
    if (!entity || released(entity)) return refuse("no character");
    out.entity=entity;
    out.animation=animation(entity);
    out.animator=out.animation?Binder::field(out.animation,animatorAt):nullptr;
    if (!b.alive(out.animator)) return refuse("no animator");
    out.root=transform(out.animator);
    const auto object=gameObject(out.animator);
    if (!object || !active(object)) return refuse("character hidden");
    out.solver=solverType?componentIn(object,solverType,false):nullptr;
    out.movement=movement?movement(entity):nullptr;
    const auto keep=[&](Object o) {if (o) out.handles.push_back(b.gchandle_new(o,false));};
    for (const auto o:{out.entity,out.animation,out.animator,out.root,out.solver,out.movement}) keep(o);

    struct Node {Object transform{};int parent=-1;std::string name;bool used{};};
    std::vector<Node> nodes{{out.root,-1,"",true}};
    for (size_t i=0;i<nodes.size();++i) {
        const auto parent=nodes[i].transform;
        const int children=childCount(parent);
        for (int c=0;c<children && nodes.size()<maxTransforms;++c) {
            const auto t=child(parent,c);
            nodes.push_back({t,int(i),text(b,name(t))});
        }
    }
    for (size_t i=1;i<nodes.size();++i) if (body_bone(nodes[i].name))
        for (int n=int(i);n>=0 && !nodes[size_t(n)].used;n=nodes[size_t(n)].parent) nodes[size_t(n)].used=true;
    // Parents come first already. Number what remains.
    std::vector<int> index(nodes.size(),-1);
    for (size_t i=0;i<nodes.size();++i) if (nodes[i].used) {
        index[i]=int(out.bones.size());
        out.bones.push_back(nodes[i].transform);
        out.bind.push_back({nodes[i].name,nodes[i].parent<0?-1:index[size_t(nodes[i].parent)]});
        keep(nodes[i].transform);
    }

    // The bind pose, from the meshes: the live pose is whatever the
    // character is doing. A bone belongs to the mesh with the most bones.
    float world[3]{1,1,1};
    scale(out.root,world);
    if (!(world[0]>1e-4f)) return refuse("character without size");
    out.size=world[0];
    const auto base=pose(out.root);
    const auto skins=componentsIn(object,skinType,true);
    struct Source {size_t bones;Object skin;};
    std::vector<Source> order;
    for (size_t i=0;i<Array::size(skins);++i) {
        const auto s=Array::data<Object>(skins)[i];
        order.push_back({Array::size(smrBones(s)),s});
        if (getBounds && setBounds) {
            out.renderers.push_back({s});
            keep(s);
        }
    }
    std::stable_sort(order.begin(),order.end(),[](const Source &a,const Source &c) {return a.bones>c.bones;});
    std::vector<char> bound(out.bones.size());
    for (const auto &source:order) {
        const auto mesh=sharedMesh(source.skin);
        const auto bones=smrBones(source.skin),matrices=mesh?bindposes(mesh):nullptr;
        const auto count=Array::size(bones);
        if (!count || Array::size(matrices)!=count) continue;
        const auto node=pose(transform(source.skin));
        const auto back=inverse(base.rotation);
        const auto at=rotate(back,node.position-base.position)*(1/world[0]);
        const auto turn=back*node.rotation;
        for (size_t i=0;i<count;++i) {
            const auto t=Array::data<Object>(bones)[i];
            const auto it=std::find(out.bones.begin(),out.bones.end(),t);
            if (it==out.bones.end() || bound[size_t(it-out.bones.begin())]) continue;
            const auto stand=stood(Array::data<Matrix>(matrices)[i]);
            if (!stand) continue;
            const auto n=size_t(it-out.bones.begin());
            out.bind[n].position=at+rotate(turn,stand->position);
            out.bind[n].rotation=normalize(turn*stand->rotation);
            bound[n]=1;
        }
    }
    out.bind[0].position={};
    out.bind[0].rotation={0,0,0,1};
    for (size_t i=1;i<out.bind.size();++i) if (!bound[i]) {
        const auto t=local(out.bones[i]);
        const auto &p=out.bind[size_t(out.bind[i].parent)];
        out.bind[i].position=p.position+rotate(p.rotation,t.position);
        out.bind[i].rotation=normalize(p.rotation*t.rotation);
    }
    return true;
}
void Engine::release(const Binder &b,Rig &rig) const {
    for (const auto h:rig.handles) if (h) b.api.gchandle_free(h);
    rig={};
}
bool Engine::exists(const Binder &b,const Rig &rig) const {
    return rig.entity && !released(rig.entity) && b.alive(rig.animator) && b.alive(rig.root) &&
           Binder::field(rig.animation,animatorAt)==rig.animator;
}
bool Engine::walking(const Rig &rig) const {
    if (!rig.movement) return false;
    const auto asks=[&](const Method<bool(Object)> &m) {return m && m(rig.movement);};
    return asks(moving) || asks(inAir) || asks(climbing);
}
void Engine::grow(const Binder &b,Rig &rig,bool grown) const {
    if (!getBounds || !setBounds) return;
    for (auto &r:rig.renderers) {
        if (r.grown==grown || !b.alive(r.object)) continue;
        std::array<float,6> now{};
        getBounds(r.object,now.data());
        if (grown) {
            r.game=r.ours=now;
            for (size_t i=3;i<6;++i) r.ours[i]=std::max(now[i]+2,3.f);
            setBounds(r.object,r.ours.data());
        } else if (now==r.ours) setBounds(r.object,r.game.data());
        r.grown=grown;
    }
}
}
