#include "actor_rig.h"
#include "live_scene.h"
#include "motion/chain.h"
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

void Engine::bind(engine::Binder &b) {
    const auto game=b.type("Beyond.Gameplay","GameInstance"),gamePlayer=b.type("Beyond.Gameplay","GamePlayer");
    const auto controller=b.type("Beyond.Gameplay.Core","PlayerController"),squadClass=b.type("Beyond.Gameplay.Core","SquadManager");
    const auto entity=b.type("Beyond.Gameplay.Core","Entity");
    const auto animated=b.type("Beyond.Gameplay.View","ComplexAnimatorComponent");
    const auto component=b.type("UnityEngine","Component"),objects=b.type("UnityEngine","GameObject");
    const auto unity=b.type("UnityEngine","Object"),transforms=b.type("UnityEngine","Transform");
    const auto skin=b.type("UnityEngine","SkinnedMeshRenderer"),mesh=b.type("UnityEngine","Mesh");
    const auto renderer=b.type("UnityEngine","Renderer");
    Object mover{},solver{};
    {
        // Without the solver class nothing places the feet of a character.
        const engine::Binder::Part part(b);
        mover=b.type("Beyond.Gameplay.Core","MovementComponent");
        solver=b.type("RootMotion.FinalIK","BipedIK");
    }
    b.call(player,game,"get_player",Class,{},true);
    b.call(mainCharacter,controller,"GetMainCharacter",Class,{},true);
    b.call(squadLoading,squadClass,"get_isSquadLoading",Boolean,{});
    b.call(slotCount,squadClass,"get_slotCount",Int32,{});
    b.call(member,squadClass,"GetMemberBySlot",Class,{integer});
    squad=b.offset(gamePlayer,"squadManager");
    b.call(released,entity,"get_markReleased",Boolean,{});
    b.call(animation,entity,"get_animatorCom",Class,{});
    b.want(movement,entity,"get_movementComponent",Class,{});
    b.want(moving,mover,"get_isMoving",Boolean,{});
    b.want(inAir,mover,"get_isInAir",Boolean,{});
    b.want(climbing,mover,"get_isClimbing",Boolean,{});
    animatorAt=b.offset(animated,"m_animator");
    b.call(transform,component,"get_transform",Class,{});
    b.call(gameObject,component,"get_gameObject",Class,{});
    b.call(active,objects,"get_activeInHierarchy",Boolean,{});
    b.call(componentIn,objects,"GetComponentInChildren",Class,{{Class},{Boolean}});
    b.call(componentsIn,objects,"GetComponentsInChildren",29,{{Class},{Boolean}});
    b.call(name,unity,"get_name",String,{});
    b.want(parent,transforms,"get_parent",Class,{});
    b.call(childCount,transforms,"get_childCount",Int32,{});
    b.call(child,transforms,"GetChild",Class,{integer});
    b.call(getPose,transforms,"GetPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(getLocal,transforms,"GetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(setLocal,transforms,"SetLocalPositionAndRotation",Void,{{ValueType},{ValueType}});
    b.call(scale,transforms,"get_lossyScale_Injected",Void,{{ValueType}});
    b.call(smrBones,skin,"get_bones",29,{});
    b.call(sharedMesh,skin,"get_sharedMesh",Class,{});
    b.call(bindposes,mesh,"get_bindposes",29,{});
    b.want(getBounds,renderer,"get_localBounds_Injected",Void,{{ValueType}});
    b.want(setBounds,renderer,"set_localBounds_Injected",Void,{{ValueType}});
    solverType=b.type_object(solver);
    skinType=b.type_object(skin);
    animatorType=b.type_object(b.type("UnityEngine","Animator"));
}
bool Engine::members(const engine::Live &,std::array<Object,4> &out) const {
    out={};
    const auto owner=player();
    const auto manager=owner?engine::field(owner,squad):nullptr;
    if (!manager || squadLoading(manager)) return false;
    const auto count=std::min(slotCount(manager),int32_t(out.size()));
    for (int32_t i=0;i<count;++i) out[size_t(i)]=member(manager,i);
    return true;
}
Object Engine::animator_of(Object entity) const {
    if (!entity || released(entity)) return nullptr;
    const auto own=animation(entity);
    return own?engine::field(own,animatorAt):nullptr;
}
bool Engine::capture(const engine::Live &live,Object entity,Rig &out,std::string &problem,bool hanging,
                     const std::unordered_set<std::string> *also) const {
    release(live,out);
    if (!entity || released(entity)) {problem="no character";return false;}
    out.entity=entity;
    out.animation=animation(entity);
    out.animator=out.animation?engine::field(out.animation,animatorAt):nullptr;
    out.movement=movement?movement(entity):nullptr;
    return take(live,out,problem,hanging,also,false);
}
bool Engine::capture_model(const engine::Live &live,Object animator,Rig &out,std::string &problem,bool hanging,
                           const std::unordered_set<std::string> *also,bool below) const {
    release(live,out);
    out.animator=animator;
    return take(live,out,problem,hanging,also,below);
}
bool Engine::take(const engine::Live &live,Rig &out,std::string &problem,bool hanging,const std::unordered_set<std::string> *also,bool below) const {
    const auto refuse=[&](const char *why) {
        problem=why;
        release(live,out);
        return false;
    };
    if (!live.alive(out.animator)) return refuse("no animator");
    out.root=transform(out.animator);
    const auto object=gameObject(out.animator);
    if (!object || !active(object)) return refuse("character hidden");
    out.solver=solverType?componentIn(object,solverType,false):nullptr;
    const auto keep=[&](Object o) {if (o) out.handles.push_back(live.keep(o,false));};
    for (const auto o:{out.entity,out.animation,out.animator,out.root,out.solver,out.movement}) keep(o);

    struct Node {Object transform{};int parent=-1;std::string name;bool used{};};
    std::vector<Node> nodes{{out.root,-1,"",true}};
    for (size_t i=0;i<nodes.size();++i) {
        const auto parent=nodes[i].transform;
        const int children=childCount(parent);
        for (int c=0;c<children && nodes.size()<maxTransforms;++c) {
            const auto t=child(parent,c);
            nodes.push_back({t,int(i),live.text(name(t))});
        }
    }
    const auto further=[&](size_t i) {return also && i && also->contains(motion::plain(nodes[i].name));};
    for (size_t i=1;i<nodes.size();++i) if (body_bone(nodes[i].name) || further(i) || (below && further(size_t(nodes[i].parent))))
        for (int n=int(i);n>=0 && !nodes[size_t(n)].used;n=nodes[size_t(n)].parent) nodes[size_t(n)].used=true;
    if (hanging) {
        std::vector<char> below(nodes.size());
        for (size_t i=1;i<nodes.size();++i) {
            const auto name=motion::plain(nodes[i].name);
            below[i]=motion::body_part(name)?name=="bip001pelvis" || name=="bip001spine":below[size_t(nodes[i].parent)];
            nodes[i].used|=below[i]!=0;
        }
    }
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
    for (size_t i=0;i<engine::length(skins);++i) {
        const auto s=engine::elements<Object>(skins)[i];
        order.push_back({engine::length(smrBones(s)),s});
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
        const auto count=engine::length(bones);
        if (!count || engine::length(matrices)!=count) continue;
        const auto node=pose(transform(source.skin));
        const auto back=inverse(base.rotation);
        const auto at=rotate(back,node.position-base.position)*(1/world[0]);
        const auto turn=back*node.rotation;
        for (size_t i=0;i<count;++i) {
            const auto t=engine::elements<Object>(bones)[i];
            const auto it=std::find(out.bones.begin(),out.bones.end(),t);
            if (it==out.bones.end() || bound[size_t(it-out.bones.begin())]) continue;
            const auto stand=stood(engine::elements<Matrix>(matrices)[i]);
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
// The prefab is the animated object itself or sits above it.
bool Engine::instance_of(const engine::Live &live,Object root,std::string_view prefab) const {
    auto t=root;
    for (int up=0;t && !ef::live::same_name(ef::live::prefab_name(live.text(name(t))),prefab);++up)
        t=parent && up<3?parent(t):nullptr;
    return t!=nullptr;
}
std::string Engine::prefab_of(const engine::Live &live,Object root) const {
    auto t=root;
    for (int up=0;t && up<4;++up) {
        if (const auto text=live.text(name(t));text.ends_with("(Clone)") || text.ends_with("_postmodel")) return ef::live::prefab_name(text);
        t=parent?parent(t):nullptr;
    }
    return live.text(name(root));
}
Object Engine::find(const engine::Live &live,Object entity,std::string_view prefab,std::string_view bone) const {
    const auto animator=animator_of(entity);
    if (!live.alive(animator)) return nullptr;
    const auto root=transform(animator);
    if (!prefab.empty() && !instance_of(live,root,prefab)) return nullptr;
    if (bone.empty()) return root;
    const auto wanted=motion::plain(bone);
    std::vector<Object> nodes{root};
    for (size_t i=0;i<nodes.size();++i) {
        if (motion::plain(live.text(name(nodes[i])))==wanted) return nodes[i];
        for (int c=0;c<childCount(nodes[i]) && nodes.size()<maxTransforms;++c) nodes.push_back(child(nodes[i],c));
    }
    return nullptr;
}
void Engine::release(const engine::Live &live,Rig &rig) const {
    for (const auto h:rig.handles) if (h) live.api.gchandle_free(h);
    rig={};
}
bool Engine::exists(const engine::Live &live,const Rig &rig) const {
    return live.alive(rig.animator) && live.alive(rig.root) &&
           (!rig.entity || (!released(rig.entity) && engine::field(rig.animation,animatorAt)==rig.animator));
}
bool Engine::walking(const Rig &rig) const {
    if (!rig.movement) return false;
    const auto asks=[&](const engine::Call<bool(Object)> &m) {return m && m(rig.movement);};
    return asks(moving) || asks(inAir) || asks(climbing);
}
void Engine::grow(const engine::Live &live,Rig &rig,bool grown,float reach) const {
    if (!getBounds || !setBounds) return;
    for (auto &r:rig.renderers) {
        if ((r.grown==grown && (!grown || r.reach==reach)) || !live.alive(r.object)) continue;
        std::array<float,6> now{};
        getBounds(r.object,now.data());
        const bool ours=r.grown && now==r.ours;
        if (grown) {
            if (!ours) r.game=now;
            r.ours=r.game;
            for (size_t i=3;i<6;++i) r.ours[i]=std::max(r.game[i]+2,3.f)+reach;
            setBounds(r.object,r.ours.data());
            r.reach=reach;
        } else if (ours) setBounds(r.object,r.game.data());
        r.grown=grown;
    }
}
}
