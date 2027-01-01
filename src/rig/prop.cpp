#include "prop.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ef::rig {
using namespace camera;
bool PropTrack::settle() {
    if (grips.empty() || keys.empty()) return false;
    const auto later=[](const Key &a,const Key &b) {return a.time<b.time;};
    if (!std::is_sorted(keys.begin(),keys.end(),later)) return false;
    for (size_t i=0;i<grips.size();++i) {
        if (i && !(grips[i-1].start<grips[i].start)) return false;
        const auto from=[&](size_t n) {
            return size_t(std::lower_bound(keys.begin(),keys.end(),Key{grips[n].start},later)-keys.begin());
        };
        grips[i].first=i?from(i):0;
        grips[i].end=i+1<grips.size()?from(i+1):keys.size();
        if (grips[i].first>=grips[i].end) return false;
    }
    return true;
}
PropTrack::Pose PropTrack::at(double time,float scale) const {
    const auto next=std::upper_bound(grips.begin(),grips.end(),time,[](double t,const Grip &g) {return t<g.start;});
    const auto &grip=next==grips.begin()?grips.front():*(next-1);
    const auto first=keys.begin()+ptrdiff_t(grip.first),end=keys.begin()+ptrdiff_t(grip.end);
    const auto after=std::upper_bound(first,end,time,[](double t,const Key &k) {return t<k.time;});
    const auto &a=after==first?*first:*(after-1);
    const auto &b=after==end?*(end-1):*after;
    const double span=b.time-a.time;
    const float t=span>0?float(std::clamp((time-a.time)/span,0.,1.)):0;
    const auto place=(a.position+(b.position-a.position)*t)*scale;
    const auto turn=normalize(grip.rotation*slerp(a.rotation,b.rotation,t));
    const auto at=grip.position+rotate(grip.rotation,place);
    const auto x=rotate(turn,{1,0,0}),y=rotate(turn,{0,1,0}),z=rotate(turn,{0,0,1});
    return {grip.bone,{x.x,y.x,z.x,at.x, x.y,y.y,z.y,at.y, x.z,y.z,z.z,at.z}};
}
size_t pose_props(std::span<const PropBone> props,const Component &part,std::span<unsigned char> palette,
                  u32 firstRow,u32 poseRows,u32 poses) {
    using Rows=std::array<float,12>;
    size_t end=0;
    for (const auto &prop:props) for (u32 side=0;side<2;++side) {
        const auto &pose=side?prop.before:prop.now;
        if (!(poses&(1u<<side)) || pose.bone<part.offset || pose.bone-part.offset>=part.count) continue;
        const auto at=[&](u32 bone) {return (size_t(firstRow)+side*poseRows+size_t(bone)*3)*16;};
        Rows hand,out;
        std::memcpy(&hand,palette.data()+at(pose.bone),sizeof(hand));
        for (size_t r=0;r<3;++r) for (size_t c=0;c<4;++c) {
            const auto *row=&hand[r*4];
            const auto &m=pose.matrix;
            out[r*4+c]=row[0]*m[c]+row[1]*m[4+c]+row[2]*m[8+c]+(c==3?row[3]:0);
        }
        std::memcpy(palette.data()+at(prop.bone),&out,sizeof(out));
        end=std::max(end,at(prop.bone)+sizeof(out));
    }
    return end;
}
}
