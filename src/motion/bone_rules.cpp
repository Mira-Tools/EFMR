#include "bone_rules.h"
#include <algorithm>
#include <cmath>

namespace ef::motion {
using namespace camera;
namespace {
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
bool same(Vec3 a,Vec3 b) {return a.x==b.x && a.y==b.y && a.z==b.z;}
// Nearer than this, a swing about the axis is the turn that it leaves out.
constexpr float parallel=.95f;
}

bool BoneRule::operator==(const BoneRule &o) const {
    return source==o.source && target==o.target && measure==o.measure && same(axis,o.axis) && same(along,o.along) &&
           same(turn,o.turn) && curve==o.curve;
}
float BoneRule::added(float degrees) const {
    if (curve.empty()) return 0;
    const auto next=std::find_if(curve.begin(),curve.end(),[&](const auto &p) {return p[0]>=degrees;});
    if (next==curve.begin()) return curve.front()[1];
    if (next==curve.end()) return curve.back()[1];
    const auto &a=*(next-1),&b=*next;
    return a[1]+(b[1]-a[1])*(degrees-a[0])/(b[0]-a[0]);
}
float measured(const BoneRule &rule,Quat bind,Quat now,Vec3 along) {
    constexpr float degrees=180/pi;
    const auto delta=normalize(inverse(bind)*now);
    if (rule.measure==BoneRule::Twist) return twist_angle(delta,rule.axis)*degrees;
    const auto q=from_to(along,rotate(delta,along));
    const Vec3 v{q.x,q.y,q.z};
    const float s=length(v);
    return s<1e-6f?0:2*std::atan2(s,q.w)*degrees*dot(v,rule.axis)/s;
}

RuleOrder order_rules(std::span<const std::array<std::string,2>> bones) {
    const auto count=bones.size();
    RuleOrder out;
    std::vector<std::vector<size_t>> after(count); // the rules that read what this one turns
    std::vector<size_t> before(count);
    for (size_t i=0;i<count;++i) for (size_t k=0;k<count;++k) if (bones[i][1]==bones[k][0]) after[i].push_back(k);
    std::vector<char> looped(count);
    std::vector<size_t> line;
    for (size_t i=0;i<count;++i) {
        std::vector<char> seen(count);
        line=after[i];
        while (!line.empty() && !looped[i]) {
            const auto k=line.back();
            line.pop_back();
            if (k==i) looped[i]=1;
            else if (!seen[k]) {
                seen[k]=1;
                line.insert(line.end(),after[k].begin(),after[k].end());
            }
        }
        if (looped[i]) out.looped.push_back(i);
    }
    for (size_t i=0;i<count;++i) if (!looped[i]) for (const auto k:after[i]) ++before[k];
    // Always the earliest rule that nothing holds up.
    std::vector<char> done(looped);
    for (size_t left=count-out.looped.size();left--;) {
        size_t i=0;
        while (done[i] || before[i]) ++i;
        done[i]=1;
        out.order.push_back(i);
        for (const auto k:after[i]) --before[k];
    }
    return out;
}

size_t RuleRig::node(void *bone,bool target) {
    auto it=std::find_if(nodes.begin(),nodes.end(),[&](const Node &n) {return n.bone==bone;});
    if (it==nodes.end()) it=nodes.insert(it,Node{bone});
    it->target|=target;
    return size_t(it-nodes.begin());
}
bool RuleRig::add(size_t index,const BoneRule &rule,std::span<const GameBone> bind,std::span<void *const> bones,std::string &why) {
    const auto find=[&](const std::string &name) {
        const auto wanted=plain(name);
        for (size_t i=0;i<bind.size();++i) if (plain(bind[i].name)==wanted) return int(i);
        why="no bone "+name;
        return -1;
    };
    const int source=find(rule.source),target=source<0?-1:find(rule.target);
    if (source<0 || target<0) return false;
    Bound b{index,rule};
    const auto &own=bind[size_t(source)];
    b.bind=own.parent<0?own.rotation:normalize(inverse(bind[size_t(own.parent)].rotation)*own.rotation);
    if (rule.measure==BoneRule::Swing) {
        b.along=rule.along;
        if (!(length(b.along)>0)) {
            float longest=1e-4f;
            for (const auto &child:bind) if (child.parent==source) {
                const auto line=child.position-own.position;
                if (const float l=length(line);l>longest) {
                    longest=l;
                    b.along=rotate(inverse(own.rotation),line*(1/l));
                }
            }
        }
        if (!(length(b.along)>0)) {why=rule.source+" has no child, so along is needed";return false;}
        if (std::abs(dot(b.along,rule.axis))>parallel) {why="swing about the length of "+rule.source;return false;}
    }
    b.source=node(bones[size_t(source)],false);
    b.target=node(bones[size_t(target)],true);
    bound.push_back(std::move(b));
    return true;
}
bool RuleRig::idle(std::span<const Value> values) const {
    return !turned && std::none_of(bound.begin(),bound.end(),[&](const Bound &b) {return values[b.index].active;});
}
// The pose of a bone once every rule that turns it has run.
const Transform &RuleRig::settle(Node &n,const Ops &ops,std::span<Transform> poses) {
    if (n.settled) return n.pose;
    n.settled=true;
    const bool rest=n.extra.w==1;
    if (n.slot>=0) {
        auto &pose=poses[size_t(n.slot)];
        if (!rest) pose.rotation=normalize(pose.rotation*n.extra);
        return n.pose=pose;
    }
    n.pose=ops.read(n.bone);
    if (!n.target) return n.pose;
    if (const auto pose=n.lease.apply({n.pose.position,n.pose.rotation},{.after=n.extra})) {
        ops.write(n.bone,{pose->position,pose->rotation});
        // The engine may store other bits than it is given.
        n.pose=ops.read(n.bone);
        n.lease.wrote({n.pose.position,n.pose.rotation});
    }
    turned|=!rest;
    return n.pose;
}
void RuleRig::run(std::span<const Value> values,const Ops &ops,std::span<void *const> bones,std::span<Transform> poses) {
    if (!std::equal(mapped.begin(),mapped.end(),bones.begin(),bones.end())) {
        mapped.assign(bones.begin(),bones.end());
        for (auto &n:nodes) {
            const auto it=std::find(mapped.begin(),mapped.end(),n.bone);
            n.slot=it==mapped.end()?-1:int(it-mapped.begin());
        }
    }
    for (auto &n:nodes) {n.settled=false;n.extra={0,0,0,1};}
    turned=false;
    for (const auto &b:bound) {
        const auto &value=values[b.index];
        if (!value.active) continue;
        const auto &from=settle(nodes[b.source],ops,poses);
        const float angle=b.rule.added(measured(b.rule,b.bind,from.rotation,b.along))*value.strength;
        auto &extra=nodes[b.target].extra;
        if (angle!=0) extra=normalize(extra*axis_angle(b.rule.turn,angle));
    }
    for (auto &n:nodes) if (n.target) settle(n,ops,poses);
}
void RuleRig::release(const Ops &ops) {
    for (auto &n:nodes) if (n.target) {
        const auto now=ops.read(n.bone);
        if (const auto pose=n.lease.release({now.position,now.rotation})) ops.write(n.bone,{pose->position,pose->rotation});
        n.lease={};
    }
    turned=false;
}
}
