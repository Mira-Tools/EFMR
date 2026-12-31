#include "chain.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ef::motion {
using namespace camera;
namespace {
constexpr float degrees=180/pi;
// Measures of a leg whose thigh is 0.4 m long, in metres.
constexpr float thighLength=.4f,thighRadius[2]{.080f,.064f},calfRadius[2]{.056f,.040f};
// Degrees and degrees per second.
constexpr float mostSwing=130,mostSpeed=540;
// How much more one strand may lift than the next, per degree between them.
constexpr float slack=1.1f,leastSlack=20,mostSlack=60;
// Neighbours further apart leave an open front, as on a coat.
constexpr float openGap=100;
// The tip follows the thigh less than the waist does.
constexpr float tipFollow=.6f;
constexpr float touch=2e-4f;
// What else hangs from the hips, by the names of its bones.
constexpr std::string_view others[]={"tail","hair","wing","weapon","prop"};

Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
Vec3 unit_of(Vec3 v) {const float n=length(v);return n>1e-6f?v*(1/n):Vec3{};}
Vec3 level(Vec3 v) {return {v.x,0,v.z};}
float between(Vec3 a,Vec3 b) {return std::acos(std::clamp(dot(a,b),-1.f,1.f))*degrees;}
float ramp(float from,float to,float x) {
    x=std::clamp((x-from)/(to-from),0.f,1.f);
    return x*x*(3-2*x);
}
// Turns a direction towards another by at most so many degrees.
Vec3 towards(Vec3 from,Vec3 to,float most) {
    const float angle=between(from,to);
    if (angle<=most) return to;
    return rotate(slerp({0,0,0,1},from_to(from,to),most/angle),from);
}
// The closest points of two segments, as the way along each.
struct Closest {float a{},b{},distance{};};
Closest closest(Vec3 p,Vec3 q,Vec3 r,Vec3 s) {
    const auto u=q-p,v=s-r,w=p-r;
    const float a=dot(u,u),e=dot(v,v),f=dot(v,w);
    float x=0,y=0;
    if (a>1e-10f && e>1e-10f) {
        const float b=dot(u,v),c=dot(u,w),det=a*e-b*b;
        x=det>1e-10f?std::clamp((b*f-c*e)/det,0.f,1.f):0;
        y=(b*x+f)/e;
        if (y<0) {y=0;x=std::clamp(-c/a,0.f,1.f);}
        else if (y>1) {y=1;x=std::clamp((b-c)/a,0.f,1.f);}
    } else if (a>1e-10f) x=std::clamp(-dot(u,w)/a,0.f,1.f);
    else if (e>1e-10f) y=std::clamp(f/e,0.f,1.f);
    return {x,y,length(p+u*x-r-v*y)};
}
}

bool body_part(std::string_view name) {
    if (name.find("twist")!=name.npos) return true;
    if (!name.starts_with("bip001")) return false;
    name.remove_prefix(6);
    if (name.empty()) return true;
    for (int side=0;side<2;++side) {
        for (const std::string_view part:{"pelvis","spine","neck","head","clavicle","upperarm","forearm","hand",
                                          "finger","thigh","calf","foot","toe"}) if (name.starts_with(part)) return true;
        if (name.front()!='l' && name.front()!='r') return false;
        name.remove_prefix(1);
        if (name.empty()) return false;
    }
    return false;
}

std::vector<Skirt::Strand> Skirt::find(std::span<const GameBone> bones,std::span<const std::string> names) {
    std::vector<std::string> plains;
    std::vector<std::vector<int>> children(bones.size());
    for (size_t i=0;i<bones.size();++i) {
        plains.push_back(plain(bones[i].name));
        if (bones[i].parent>=0 && !body_part(plains[i])) children[size_t(bones[i].parent)].push_back(int(i));
    }
    const auto index=[&](std::string_view name) {
        const auto it=std::find(plains.begin(),plains.end(),name);
        return it==plains.end()?-1:int(it-plains.begin());
    };
    const int hips[]={index("bip001lthigh"),index("bip001rthigh")},knee=index("bip001lcalf");
    if (hips[0]<0 || hips[1]<0 || knee<0) return {};
    const auto at=[&](int i) {return bones[size_t(i)].position;};
    const auto middle=(at(hips[0])+at(hips[1]))*.5f;
    const float scale=length(at(knee)-at(hips[0]))/thighLength;

    std::vector<Strand> found;
    const auto walk=[&](auto &self,int bone) -> void {
        Strand strand;
        for (int b=bone;b>=0;) {
            strand.push_back(b);
            const auto &below=children[size_t(b)];
            std::vector<int> longer;
            for (const int c:below) if (!children[size_t(c)].empty()) longer.push_back(c);
            if (longer.size()>1 || (longer.empty() && below.size()>1 && strand.size()==1)) {
                // A bone that carries strands is not part of one.
                for (const int c:below) self(self,c);
                return;
            }
            b=longer.size()==1?longer[0]:below.size()==1?below[0]:-1;
        }
        if (strand.size()>1) found.push_back(std::move(strand));
    };
    for (const auto top:{index("bip001pelvis"),index("bip001spine")})
        if (top>=0) for (const int c:children[size_t(top)]) walk(walk,c);

    if (!names.empty()) {
        std::erase_if(found,[&](const Strand &s) {
            return std::none_of(s.begin(),s.end(),[&](int b) {
                return std::any_of(names.begin(),names.end(),[&](const auto &n) {return plains[size_t(b)].find(plain(n))!=std::string::npos;});
            });
        });
        return found;
    }
    std::erase_if(found,[&](const Strand &s) {
        const auto line=at(s.back())-at(s.front()),from=at(s.front())-middle;
        const float reach=length(line);
        const auto &name=plains[size_t(s.front())];
        return std::any_of(std::begin(others),std::end(others),[&](std::string_view n) {return name.find(n)!=name.npos;}) || reach<.1f*scale || line.y>-.42f*reach || length(level(from))>.4f*scale ||
            from.y<-.15f*scale || from.y>.45f*scale || at(s.back()).y>middle.y;
    });
    // Around the body, not on one side of it.
    std::vector<float> around;
    for (const auto &s:found) {
        const auto d=at(s.back())-middle;
        around.push_back(std::atan2(d.x,d.z)*degrees);
    }
    std::sort(around.begin(),around.end());
    float open=around.empty()?360:around.front()+360-around.back();
    for (size_t i=1;i<around.size();++i) open=std::max(open,around[i]-around[i-1]);
    if (found.size()<4 || open>150) found.clear();
    return found;
}

Skirt::Skirt(std::span<const GameBone> bones,std::span<const Strand> strands) {
    std::vector<std::string> plains;
    for (const auto &b:bones) plains.push_back(plain(b.name));
    const auto index=[&](const std::string &name) {
        const auto it=std::find(plains.begin(),plains.end(),name);
        if (it==plains.end()) throw std::runtime_error("character has no bone "+name);
        return int(it-plains.begin());
    };
    const auto at=[&](int i) {return bones[size_t(i)].position;};
    for (size_t side=0;side<2;++side) {
        const std::string s=side?"r":"l";
        limbs[side]={index("bip001"+s+"thigh"),index("bip001"+s+"calf"),index("bip001"+s+"foot")};
    }
    unit=length(at(limbs[0][1])-at(limbs[0][0]))/thighLength;
    if (!(unit>.1f)) throw std::runtime_error("legs without length");
    for (size_t side=0;side<2;++side) {
        const auto &l=limbs[side];
        stand[side*2]={at(l[0]),at(l[1]),thighRadius[0]*unit,thighRadius[1]*unit};
        stand[side*2+1]={at(l[1]),at(l[2]),calfRadius[0]*unit,calfRadius[1]*unit};
    }
    const auto middle=(at(limbs[0][0])+at(limbs[1][0]))*.5f;
    std::vector<char> holding(bones.size());
    for (const auto &strand:strands) {
        if (strand.size()<2) continue;
        Part part;
        int top=bones[size_t(strand[0])].parent;
        if (top<0) continue;
        part.above=normalize(bones[size_t(top)].rotation);
        for (;top>0 && !body_part(plains[size_t(top)]);top=bones[size_t(top)].parent) holding[size_t(top)]=1;
        const auto known=std::find_if(carriers.begin(),carriers.end(),[&](const Carrier &c) {return c.bone==top;});
        part.carrier=int(known-carriers.begin());
        if (known==carriers.end()) carriers.push_back({top,at(top),normalize(bones[size_t(top)].rotation)});
        auto out=level(at(strand[0])-middle);
        if (length(out)<.02f*unit) out=level(at(strand.back())-middle);
        if (length(out)<1e-3f) out={0,0,1};
        part.out=unit_of(out);
        part.axis=unit_of(cross({0,-1,0},part.out));
        part.azimuth=std::atan2(part.out.x,part.out.z)*degrees;
        const float left=length(level(at(strand[0])-at(limbs[0][0]))),right=length(level(at(strand[0])-at(limbs[1][0])));
        const float sum=std::max(left*left+right*right,1e-6f);
        part.share[0]=right*right/sum;
        part.share[1]=left*left/sum;
        for (size_t i=0;i<strand.size();++i) {
            const auto &bone=bones[size_t(strand[i])];
            Joint j;
            j.bone=strand[i];
            j.place=bone.position;
            j.turn=normalize(bone.rotation);
            const auto parent=size_t(bone.parent);
            j.offset=rotate(inverse(normalize(bones[parent].rotation)),bone.position-bones[parent].position);
            const auto line=i+1<strand.size()?at(strand[i+1])-bone.position:Vec3{};
            j.length=length(line);
            // The last bone has nothing below it to point at. The mesh goes on
            // for about one more joint.
            if (j.length<1e-4f && i) {j.rest=part.joints.back().rest;j.length=part.joints.back().length;}
            else j.rest=j.length<1e-4f?Vec3{0,-1,0}:unit_of(line);
            j.out=unit_of(cross(part.axis,j.rest));
            if (length(j.out)<.5f) j.out=part.out;
            part.joints.push_back(j);
        }
        parts.push_back(std::move(part));
    }
    std::stable_sort(parts.begin(),parts.end(),[](const Part &a,const Part &b) {return a.azimuth<b.azimuth;});
    for (size_t i=0;i<bones.size();++i) if (holding[i]) {
        const auto &p=bones[size_t(bones[i].parent)];
        const auto back=inverse(normalize(p.rotation));
        held.push_back({int(i),rotate(back,bones[i].position-p.position),normalize(back*bones[i].rotation),true});
    }
}

Skirt::Overlap Skirt::overlap(const Capsule &c,Vec3 a,Vec3 b,float radius) {
    const auto near=closest(a,b,c.from,c.to);
    return {(c.start+(c.end-c.start)*near.b)*radius-near.distance,near.a};
}
// What the bind pose already overlaps is how the clothes fit.
void Skirt::measure(float radius) {
    measured=radius;
    for (auto &part:parts) for (auto &j:part.joints) for (size_t k=0;k<stand.size();++k)
        j.sunk[k]=std::max(0.f,overlap(stand[k],j.place,j.place+j.rest*j.length,radius).depth);
}
std::array<float,4> Skirt::stuck(const Legs &legs,Vec3 at) const {
    std::array<float,4> out;
    for (size_t k=0;k<legs.size();++k) out[k]=overlap(legs[k],at,at,measured).depth;
    return out;
}
// How deep a bone from a place in a direction reaches into the legs. No
// turn frees a joint that is inside a leg itself, but its far end is free.
float Skirt::worst(const Joint &j,const Legs &legs,Vec3 at,Vec3 direction,const std::array<float,4> &stuck) const {
    float most=-1;
    const auto end=at+direction*j.length;
    for (size_t k=0;k<legs.size();++k) {
        const auto near=overlap(legs[k],at,end,measured);
        most=std::max({most,near.depth-std::max(j.sunk[k],stuck[k]*(1-near.along)),
                       overlap(legs[k],end,end,measured).depth-j.sunk[k]});
    }
    return most;
}

// Lifts each bone outwards by the least turn that keeps it off the legs.
void Skirt::clear(Part &part,const Legs &legs,const std::vector<Vec3> &from,float fall) {
    auto at=part.joints[0].place;
    for (size_t i=0;i<part.joints.size();++i) {
        auto &j=part.joints[i];
        const auto inside=stuck(legs,at);
        const auto turned=[&](float angle) {return rotate(axis_angle(part.axis,angle),from[i]);};
        const float room=mostSwing-std::atan2(dot(from[i],j.out),dot(from[i],j.rest))*degrees;
        float lift=0,deep=worst(j,legs,at,from[i],inside);
        if (deep>touch) {
            float low=0,best=0,least=deep;
            bool out=false;
            while (!out && lift<room) {
                low=lift;
                // No point of the bone moves further than its tip, so the
                // turn that frees it is not skipped.
                lift=std::min(lift+deep/j.length*degrees+.5f,room);
                deep=worst(j,legs,at,turned(lift),inside);
                if (deep<least) {least=deep;best=lift;}
                out=deep<=touch;
            }
            if (out) for (int n=0;n<6;++n) {
                const float half=(low+lift)*.5f;
                (worst(j,legs,at,turned(half),inside)>touch?low:lift)=half;
            } else lift=best;
        }
        // Out at once, back at the speed of cloth.
        if (const float slow=std::min(j.lift-fall,room);slow>lift && worst(j,legs,at,turned(slow),inside)<=touch) lift=slow;
        j.lift=lift;
        j.now=turned(lift);
        at=at+j.now*j.length;
    }
}
// Raises strands whose neighbours were pushed far away from them.
void Skirt::spread() {
    const size_t n=parts.size();
    if (n<2) return;
    const auto lift=[](const Joint &j) {return std::atan2(dot(j.now,j.out),dot(j.now,j.rest))*degrees;};
    const auto pull=[&](Part &part,const Part &by,float gap) {
        if (gap>openGap) return;
        const float most=std::clamp(gap*slack,leastSlack,mostSlack);
        for (size_t i=0;i<std::min(part.joints.size(),by.joints.size());++i) {
            auto &j=part.joints[i];
            const float missing=lift(by.joints[i])-most-lift(j);
            if (missing<=.01f) continue;
            j.now=rotate(axis_angle(part.axis,missing),j.now);
            part.raised=true;
        }
    };
    const auto gap=[&](size_t a,size_t b) {
        const float g=parts[b].azimuth-parts[a].azimuth;
        return b?g:g+360;
    };
    // Twice around either way, as the highest one can be anywhere.
    for (size_t i=1;i<=2*n;++i) pull(parts[i%n],parts[(i-1)%n],gap((i-1)%n,i%n));
    for (size_t i=2*n;i>0;--i) pull(parts[(i-1)%n],parts[i%n],gap((i-1)%n,i%n));
}

void Skirt::solve(std::span<const Vec3> position,std::span<const Quat> rotation,Vec3 down,float dt,
                  const SkirtSettings &s,std::vector<Placement> &out) {
    if (measured!=s.radius) measure(s.radius);
    dt=std::clamp(dt,0.f,.1f);
    const float keep=started?std::pow(std::clamp(s.smoothing,0.f,.999f),dt*60):0;
    const float fall=started?mostSpeed*dt:360.f;
    struct Lean {Quat turn;float raise[2];Vec3 way[2];};
    std::vector<Lean> leans;
    for (auto &c:carriers) {
        // Everything else happens in the bind pose of the bone the strands
        // hang from, where only the legs and gravity move.
        const auto b=size_t(c.bone);
        const auto back=normalize(c.turn*inverse(rotation[b]));
        const auto seen=[&](int bone) {return c.place+rotate(back,position[size_t(bone)]-position[b]);};
        Lean lean{{0,0,0,1},{},{}};
        for (size_t side=0;side<2;++side) {
            const auto &l=limbs[side];
            c.legs[side*2]=stand[side*2];
            c.legs[side*2+1]=stand[side*2+1];
            c.legs[side*2].from=seen(l[0]);
            c.legs[side*2].to=c.legs[side*2+1].from=seen(l[1]);
            c.legs[side*2+1].to=seen(l[2]);
            const auto was=unit_of(stand[side*2].to-stand[side*2].from),is=unit_of(c.legs[side*2].to-c.legs[side*2].from);
            lean.raise[side]=between(was,is);
            lean.way[side]=unit_of(level(is-was));
        }
        // A body upside down keeps its strands: there is no single way for
        // them to fall, and picking one would flip them.
        const auto pull=unit_of(rotate(back,down));
        const float tilt=between({0,-1,0},pull);
        lean.turn=slerp({0,0,0,1},from_to({0,-1,0},pull),std::clamp(s.gravity,0.f,1.f)*(1-ramp(100,165,tilt)));
        leans.push_back(lean);
    }
    std::vector<Vec3> from;
    for (auto &part:parts) {
        const auto &lean=leans[size_t(part.carrier)];
        float swing=0;
        for (size_t side=0;side<2;++side)
            swing+=s.follow*lean.raise[side]*std::max(0.f,dot(part.out,lean.way[side]))*part.share[side];
        swing=std::min(swing,mostSwing);
        from.clear();
        const float last=float(part.joints.size()-1);
        for (size_t i=0;i<part.joints.size();++i) {
            auto &j=part.joints[i];
            const float follow=1+(tipFollow-1)*float(i)/last;
            auto want=rotate(axis_angle(part.axis,swing*follow),rotate(lean.turn,j.rest));
            want=towards(j.rest,want,mostSwing);
            j.eased=started?towards(j.eased,want,std::min(between(j.eased,want)*(1-keep),fall)):want;
            from.push_back(j.eased);
        }
        part.raised=false;
        clear(part,carriers[size_t(part.carrier)].legs,from,fall);
    }
    spread();
    for (auto &part:parts) if (part.raised) {
        from.clear();
        for (const auto &j:part.joints) from.push_back(j.now);
        std::vector<float> kept;
        for (auto &j:part.joints) {kept.push_back(j.lift);j.lift=0;}
        clear(part,carriers[size_t(part.carrier)].legs,from,fall);
        for (size_t i=0;i<kept.size();++i) part.joints[i].lift=std::max(part.joints[i].lift,kept[i]);
    }
    started=true;
    out.insert(out.end(),held.begin(),held.end());
    for (const auto &part:parts) {
        auto above=part.above;
        for (const auto &j:part.joints) {
            const auto turn=normalize(from_to(j.rest,j.now)*j.turn);
            out.push_back({j.bone,j.offset,normalize(inverse(above)*turn),true});
            above=turn;
        }
    }
}

float Skirt::depth() const {
    float most=0;
    for (const auto &part:parts) {
        const auto &legs=carriers[size_t(part.carrier)].legs;
        auto at=part.joints[0].place;
        auto inside=stuck(legs,at);
        for (const auto &j:part.joints) {
            most=std::max(most,worst(j,legs,at,j.now,inside));
            at=at+j.now*j.length;
            inside={};
        }
    }
    return most;
}
}
