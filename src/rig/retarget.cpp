#include "retarget.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ef::rig {
namespace {
constexpr Affine identity{1,0,0,0, 0,1,0,0, 0,0,1,0};
// The rest pose of every renderer of the game, backwards.
constexpr Affine meshBasis{1,0,0,0, 0,0,-1,0, 0,1,0,0};

Affine operator*(const Affine &a,const Affine &b) {
    Affine out;
    for (int r=0;r<3;++r) for (int c=0;c<4;++c)
        out[r*4+c]=a[r*4]*b[c]+a[r*4+1]*b[4+c]+a[r*4+2]*b[8+c]+(c==3?a[r*4+3]:0.f);
    return out;
}
Affine turned(const Affine &rotation,const std::array<float,3> &position,float scale) {
    auto out=rotation;
    for (int r=0;r<3;++r) {
        for (int c=0;c<3;++c) out[r*4+c]*=scale;
        out[r*4+3]=position[r];
    }
    return out;
}
Affine turn(const std::array<float,4> &q) {
    const auto [x,y,z,w]=q;
    return {1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),0,
            2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),0,
            2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),0};
}
Affine transposed(const Affine &m) {
    return {m[0],m[4],m[8],0, m[1],m[5],m[9],0, m[2],m[6],m[10],0};
}
bool invert(const Affine &m,Affine &out) {
    const float a=m[5]*m[10]-m[6]*m[9],b=m[6]*m[8]-m[4]*m[10],c=m[4]*m[9]-m[5]*m[8];
    const float det=m[0]*a+m[1]*b+m[2]*c;
    if (!(std::abs(det)>1e-12f)) return false;
    const float d=1/det;
    out={a*d,(m[2]*m[9]-m[1]*m[10])*d,(m[1]*m[6]-m[2]*m[5])*d,0,
         b*d,(m[0]*m[10]-m[2]*m[8])*d,(m[2]*m[4]-m[0]*m[6])*d,0,
         c*d,(m[1]*m[8]-m[0]*m[9])*d,(m[0]*m[5]-m[1]*m[4])*d,0};
    for (int r=0;r<3;++r) out[r*4+3]=-(out[r*4]*m[3]+out[r*4+1]*m[7]+out[r*4+2]*m[11]);
    return true;
}
// The rotation in a transform whose axes may carry a scale.
bool rotation(const Affine &m,Affine &out) {
    for (int c=0;c<3;++c) {
        const float length=std::sqrt(m[c]*m[c]+m[4+c]*m[4+c]+m[8+c]*m[8+c]);
        if (!(length>1e-6f)) return false;
        for (int r=0;r<3;++r) out[r*4+c]=m[r*4+c]/length;
    }
    out[3]=out[7]=out[11]=0;
    return true;
}
bool finite(std::span<const float> values) {
    return std::all_of(values.begin(),values.end(),[](float x){return std::isfinite(x);});
}
template<size_t N> bool unit(const std::array<float,N> &q) {
    float sum=0;
    for (float x:q) sum+=x*x;
    return std::abs(sum-1)<1e-2f;
}
template<class T> bool read(const View &v,std::vector<T> &out,size_t most) {
    if (!v.data || v.data->image || v.data->mapped || v.data->stride!=16) return false;
    const auto bytes=v.read();
    if (bytes.empty() || bytes.size()%sizeof(T) || bytes.size()/sizeof(T)>most) return false;
    out.resize(bytes.size()/sizeof(T));
    std::memcpy(out.data(),bytes.data(),bytes.size());
    return true;
}
}

bool keeps_mesh_space(std::span<const unsigned char> record) {
    float y,z;
    if (record.size()<48) return false;
    std::memcpy(&y,record.data()+16+4,sizeof(y));
    std::memcpy(&z,record.data()+32+4,sizeof(z));
    return std::abs(z)>std::abs(y);
}

std::shared_ptr<const Retarget> Retarget::load(const View &sources,const View &nodes,u32 bones) {
    std::vector<SourceBone> from;
    std::vector<TargetNode> to;
    if (!read(sources,from,65536) || !read(nodes,to,65536)) return {};
    auto out=std::make_shared<Retarget>();
    for (size_t i=0;i<from.size();++i) {
        const auto &s=from[i];
        if (s.parent<-1 || s.parent>=int(i) || s.matrix<-1 || s.matrix>=int64_t(bones) || !finite(s.pose)) return {};
        out->sources.push_back({s.pose,s.parent,s.matrix});
    }
    for (size_t i=0;i<to.size();++i) {
        const auto &n=to[i];
        const bool driven=n.mode!=TargetNode::Rest;
        if (n.parent<-1 || n.parent>=int(i) || n.source<-1 || n.source>=int64_t(from.size()) || n.mode>TargetNode::Free ||
            (driven && n.source<0) || !finite(n.position) || !unit(n.rotation) || !(n.scale>0) || !std::isfinite(n.scale))
            return {};
        if (driven && (!finite(n.sourcePosition) || !unit(n.sourceRotation) || !(n.sourceScale>0) ||
                       !std::isfinite(n.sourceScale) || !std::isfinite(n.ratio))) return {};
        Node node{n,turn(n.rotation),false,false};
        if (driven) {
            // What the rest poses differ by. A change of the source then lands on the node's own rest pose.
            node.turn=node.turn*transposed(turn(n.sourceRotation));
            const int above=from[n.source].parent;
            node.beside=n.parent>=0 && above>=0 && to[n.parent].source==above;
            // Below nodes that follow their source exactly, the matrix itself is the answer.
            node.untouched=n.mode==TargetNode::Same && (n.parent<0 || (node.beside && out->nodes[n.parent].untouched));
        }
        out->nodes.push_back(node);
    }
    return out;
}

// How far a node stands from its source, which is the same for everything
// below it that the package does not change.
bool Retarget::shifted(int index,const std::vector<Affine> &placed) const {
    auto &shift=shifts[index];
    if (!shift.known) {
        Affine back;
        shift.known=true;
        shift.valid=invert(world[nodes[index].rest.source],back);
        if (shift.valid) shift.value=placed[index]*back;
    }
    return shift.valid;
}

const std::vector<Affine> *Retarget::solve(const Lane &in) const {
    auto &last=cache[{in.slot,in.lane}];
    if (last.revision==in.revision && !last.nodes.empty()) return &last.nodes;
    const auto &basis=in.meshSpace?meshBasis:identity;
    const float shrink=1/in.scale;
    last.nodes.clear();
    world.resize(sources.size());
    for (size_t i=0;i<sources.size();++i) {
        const auto &s=sources[i];
        if (s.matrix<0) {
            // Nothing tells what the game does with this bone. Let it hang from its parent.
            world[i]=(s.parent<0?basis:world[s.parent])*s.pose;
            continue;
        }
        Affine skin;
        const auto at=size_t(s.matrix)*sizeof(skin);
        if (at+sizeof(skin)>in.rows.size()) return nullptr;
        std::memcpy(&skin,in.rows.data()+at,sizeof(skin));
        for (float &x:skin) x*=shrink;
        world[i]=skin*s.pose;
    }
    shifts.assign(nodes.size(),{});
    last.nodes.resize(nodes.size());
    for (size_t i=0;i<nodes.size();++i) {
        const auto &node=nodes[i];
        const auto &rest=node.rest;
        auto &out=last.nodes[i];
        if (node.untouched) {out=world[rest.source];continue;}
        if (rest.mode==TargetNode::Same && node.beside && shifted(rest.parent,last.nodes)) {
            out=shifts[rest.parent].value*world[rest.source];
            shifts[i]=shifts[rest.parent];
            continue;
        }
        // A skeleton of its own stands where the game's stands.
        const int above=rest.source<0?-1:sources[rest.source].parent;
        const auto &game=above<0?basis:world[above];
        const auto &parent=rest.parent<0?game:last.nodes[rest.parent];
        Affine back,own;
        // The game can scale a part away. Its rest pose is all there is then.
        const bool driven=rest.mode!=TargetNode::Rest && invert(game,back);
        if (driven) back=back*world[rest.source];
        if (!driven || !rotation(back,own)) {
            out=parent*turned(turn(rest.rotation),rest.position,rest.scale);
            continue;
        }
        if (rest.mode==TargetNode::Same) {out=parent*back;continue;}
        auto position=rest.position;
        if (rest.mode!=TargetNode::Limb) {
            std::array<float,3> moved;
            for (int k=0;k<3;++k) moved[k]=back[k*4+3]-rest.sourcePosition[k];
            const float size=rest.scale/rest.sourceScale;
            if (rest.mode==TargetNode::Hips) hips=std::hypot(moved[0],moved[1],moved[2]);
            for (int k=0;k<3;++k) position[k]+=rest.mode==TargetNode::Hips?moved[k]*rest.ratio:
                (node.turn[k*4]*moved[0]+node.turn[k*4+1]*moved[1]+node.turn[k*4+2]*moved[2])*size;
        }
        out=parent*turned(node.turn*own,position,rest.scale);
    }
    last.revision=in.revision;
    return &last.nodes;
}

void Retarget::collect(int index,std::vector<bool> &bones) const {
    auto world=[&](int i) {
        while (i>=0 && sources[i].matrix<0) i=sources[i].parent;
        if (i>=0) bones[sources[i].matrix]=true;
    };
    for (;index>=0;index=nodes[index].rest.parent) {
        const auto &node=nodes[index];
        if (node.rest.source<0) continue;
        if (node.rest.mode!=TargetNode::Rest) world(node.rest.source);
        if (node.untouched) return;
        if (node.rest.mode!=TargetNode::Rest || node.rest.parent<0) world(sources[node.rest.source].parent);
    }
}

std::shared_ptr<const RetargetedMesh> RetargetedMesh::load(std::shared_ptr<const Retarget> skeleton,const View &binds,u32 palette) {
    auto out=std::make_shared<RetargetedMesh>();
    if (!skeleton || !read(binds,out->bones,256)) return {};
    out->needs.resize(palette);
    for (const auto &bone:out->bones) {
        if (bone.node<0 || size_t(bone.node)>=skeleton->size() || !finite(bone.bind)) return {};
        skeleton->collect(bone.node,out->needs);
    }
    out->skeleton=std::move(skeleton);
    return out;
}

bool RetargetedMesh::write(const Retarget::Lane &lane,std::span<unsigned char> out) const {
    const auto *nodes=skeleton->solve(lane);
    if (!nodes || out.size()<bytes()) return false;
    auto *target=out.data();
    for (const auto &bone:bones) {
        auto matrix=(*nodes)[bone.node]*bone.bind;
        for (float &x:matrix) x*=lane.scale;
        if (!finite(matrix)) return false;
        std::memcpy(target,&matrix,sizeof(matrix));
        target+=sizeof(matrix);
    }
    return true;
}

Retarget::Lane RetargetRecipe::lane(std::span<const unsigned char> palette,uint64_t revision,u32 side) const {
    const auto begin=std::min(first+side*span,palette.size());
    return {palette.subspan(begin,std::min(span,palette.size()-begin)),scale,meshSpace,slot,side,revision};
}
} // namespace ef::rig
