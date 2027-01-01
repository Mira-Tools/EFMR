#include "loop.h"
#include <algorithm>
#include <cmath>

namespace ef::motion {
namespace {
constexpr float ahead=.2f;      // seconds that the speed of a joint counts for
constexpr float briefness=.25f; // how much a short loop has to be better
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(camera::dot(v,v));}
// Keeps a speed from carrying the pose further away than it is.
Vec3 tamed(Vec3 speed,Vec3 offset,float seconds,float slack) {
    const float way=length(speed)*seconds,most=2*length(offset)+slack;
    return way>most?speed*(most/way):speed;
}
}

size_t Take::add(size_t bones) {
    all.push_back({bones,size(),{}});
    return all.size()-1;
}
void Take::frame(float time) {
    moments.push_back(time);
    for (auto &t:all) {
        const auto old=t.poses.size();
        t.poses.resize(old+t.bones);
        if (old) std::copy_n(t.poses.begin()+ptrdiff_t(old-t.bones),t.bones,t.poses.begin()+ptrdiff_t(old));
    }
}
void Take::put(size_t track,std::span<const Transform> poses) {
    auto &t=all[track];
    if (poses.size()!=t.bones || t.poses.size()<t.bones) return;
    std::copy(poses.begin(),poses.end(),t.poses.end()-ptrdiff_t(t.bones));
}
std::span<const Transform> Take::at(size_t track,size_t frame) const {
    const auto &t=all[track];
    return std::span(t.poses).subspan((frame-t.joined)*t.bones,t.bones);
}
void Take::sample(size_t track,float time,std::span<Transform> out) const {
    const auto &t=all[track];
    if (t.joined>=size() || out.size()!=t.bones) return;
    const auto from=moments.begin()+ptrdiff_t(t.joined);
    const auto next=std::upper_bound(from,moments.end(),time);
    const auto b=next==moments.end()?size()-1:size_t(next-moments.begin()),a=next==from?b:size_t(next-moments.begin())-1;
    const auto pa=at(track,a),pb=at(track,b);
    const float span=moments[b]-moments[a],f=span>0?std::clamp((time-moments[a])/span,0.f,1.f):0;
    for (size_t i=0;i<out.size();++i)
        out[i]={pa[i].position+(pb[i].position-pa[i].position)*f,camera::slerp(pa[i].rotation,pb[i].rotation,f)};
}

LoopFinder::LoopFinder(const Take &take,size_t track,std::span<const int> parents,std::span<const int> wanted):joints(wanted.size()) {
    std::vector<Transform> body(parents.size());
    for (size_t f=0;f<take.size();++f) {
        if (!take.reached(track,f)) continue;
        const auto local=take.at(track,f);
        for (size_t i=0;i<body.size();++i) {
            body[i]=local[i];
            if (parents[i]<0) continue;
            const auto &p=body[size_t(parents[i])];
            body[i]={p.position+camera::rotate(p.rotation,local[i].position),camera::normalize(p.rotation*local[i].rotation)};
        }
        times.push_back(take.times()[f]);
        for (const int j:wanted) place.push_back(body[size_t(j)].position);
    }
    speed.resize(place.size());
    for (size_t f=0;f<times.size();++f) {
        const auto a=f?f-1:f,b=std::min(f+1,times.size()-1);
        const float dt=times[b]-times[a];
        for (size_t j=0;j<joints && dt>0;++j) speed[f*joints+j]=(place[b*joints+j]-place[a*joints+j])*(1/dt);
    }
}
float LoopFinder::gap(size_t a,size_t b) const {
    float sum=0;
    for (size_t j=0;j<joints;++j) {
        const auto d=place[a*joints+j]-place[b*joints+j],v=(speed[a*joints+j]-speed[b*joints+j])*ahead;
        sum+=camera::dot(d,d)+camera::dot(v,v);
    }
    return joints?std::sqrt(sum/float(joints)):0;
}
size_t LoopFinder::at(float time) const {
    return size_t(std::lower_bound(times.begin(),times.end(),time-1e-4f)-times.begin());
}
std::optional<Loop> LoopFinder::best(float from,float to,float shortest) const {
    std::optional<Loop> out;
    float lowest=0;
    for (size_t a=at(from);a<times.size() && times[a]+shortest<=to+1e-4f;++a)
        for (size_t b=at(times[a]+shortest);b<times.size() && times[b]<=to+1e-4f;++b) {
            const float g=gap(a,b),score=g*(1+briefness/(times[b]-times[a]));
            if (out && score>=lowest) continue;
            lowest=score;
            out=Loop{times[a],times[b],g};
        }
    return out;
}
std::optional<Loop> LoopFinder::back(float end,float from,float latest) const {
    const auto b=std::min(at(end),times.empty()?0:times.size()-1);
    std::optional<Loop> out;
    for (size_t a=at(from);a<b && times[a]<=latest+1e-4f;++a)
        if (const float g=gap(a,b);!out || g<out->gap) out=Loop{times[a],times[b],g};
    return out;
}

Vec3 turn_of(Quat q) {
    if (q.w<0) q={-q.x,-q.y,-q.z,-q.w};
    const float s=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z);
    const float k=s>1e-6f?2*std::atan2(s,q.w)/s:2;
    return {q.x*k,q.y*k,q.z*k};
}
Quat turned(Vec3 turn) {
    const float angle=length(turn),s=angle>1e-6f?std::sin(angle/2)/angle:.5f;
    return camera::normalize({turn.x*s,turn.y*s,turn.z*s,std::cos(angle/2)});
}

void Seam::begin(std::span<const Transform> shown,std::span<const Transform> shownBefore,float shownStep,
                 std::span<const Transform> next,std::span<const Transform> nextBefore,float nextStep,float seconds) {
    parts.assign(shown.size(),{});
    time=0;
    length=seconds;
    const auto rate=[](float step) {return step>1e-5f?1/step:0;};
    const float a=rate(shownStep),b=rate(nextStep);
    for (size_t i=0;i<parts.size();++i) {
        auto &p=parts[i];
        p.offset=shown[i].position-next[i].position;
        p.turn=turn_of(shown[i].rotation*inverse(next[i].rotation));
        p.speed=tamed((shown[i].position-shownBefore[i].position)*a-(next[i].position-nextBefore[i].position)*b,p.offset,seconds,.02f);
        p.spin=tamed(turn_of(shown[i].rotation*inverse(shownBefore[i].rotation))*a-
                     turn_of(next[i].rotation*inverse(nextBefore[i].rotation))*b,p.turn,seconds,.1f);
    }
    if (!(length>0)) parts.clear();
}
void Seam::step(float seconds) {
    time+=seconds;
    if (time>=length) parts.clear();
}
void Seam::apply(std::span<Transform> poses) const {
    if (parts.empty()) return;
    // Fifth-order curves from 1 and from a slope of 1 to a standstill at 0.
    const float s=time/length,s2=s*s,s3=s2*s;
    const float stay=1-s3*(10-15*s+6*s2),go=(s-s3*(6-8*s+3*s2))*length;
    for (size_t i=0;i<parts.size() && i<poses.size();++i) {
        const auto &p=parts[i];
        poses[i].position=poses[i].position+p.offset*stay+p.speed*go;
        poses[i].rotation=camera::normalize(turned(p.turn*stay+p.spin*go)*poses[i].rotation);
    }
}
}
