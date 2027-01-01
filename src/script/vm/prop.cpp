#include "machine.h"
#include <cmath>
#include <cstring>

namespace ef::script {
// The props of a layout at this frame's time and at that of the last frame.
std::span<const rig::PropBone> Machine::prop_bones(const SkeletonLayout &layout) {
    propBones.clear();
    for (const auto &[bone,id]:layout.props) {
        const auto &declared=program.props.at(id);
        auto &state=props[id];
        if (state.track.keys.empty()) {
            const auto source=view(declared.keys);
            if (!source.data || source.data->image) throw Fault{"unavailable prop track"};
            const auto bytes=source.read();
            constexpr size_t row=8*sizeof(float);
            if (bytes.empty() || bytes.size()%row) throw Fault{"invalid prop track size"};
            rig::PropTrack track;
            track.grips=declared.grips;
            for (size_t at=0;at<bytes.size();at+=row) {
                float v[8];
                std::memcpy(v,bytes.data()+at,row);
                const camera::Quat turn{v[4],v[5],v[6],v[7]};
                for (const float x:v) if (!std::isfinite(x)) throw Fault{"invalid prop track"};
                if (!(dot(turn,turn)>1e-6f)) throw Fault{"invalid prop track"};
                track.keys.push_back({v[0],{v[1],v[2],v[3]},camera::normalize(turn)});
            }
            if (!track.settle()) throw Fault{"prop track without keys for a parent"};
            state.track=std::move(track);
        }
        if (state.frame!=frameNo) {
            const float time=eval(declared.time),scale=declared.scale?eval(declared.scale):1.f;
            const auto next=state.track.at(std::isfinite(time)?time:0,std::isfinite(scale)?scale:1.f);
            state.before=state.frame && frameNo-state.frame==1?state.now:next;
            state.now=next;
            state.frame=frameNo;
        }
        propBones.push_back({bone,state.now,state.before});
    }
    return propBones;
}
} // namespace ef::script
