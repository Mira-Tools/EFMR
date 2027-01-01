#include "machine.h"
#include <algorithm>
#include <cmath>

namespace ef::script {
// Runs once all commands, keys, menus and curves of the frame settled the
// variables. A value that cannot be used switches its rule off, which hands
// the object back to the game.
void Machine::update_engine() {
    auto &state=program.engine;
    auto guarded=[&](auto evaluate) {
        try {return evaluate();} catch (const Fault &e) {record_fault(e.what);}
        return false;
    };
    bool changed=false;
    for (size_t i=0;i<state.nodes.size();++i) {
        const auto &in=program.nodeInputs[i];
        EngineNodeValue next;
        const bool usable=guarded([&] {
            if (in.active && eval(in.active)==0) return false;
            float length=0,norm=1;
            if (in.offset[0]) for (size_t k=0;k<3;++k) {
                next.offset[k]=eval(in.offset[k]);
                length+=next.offset[k]*next.offset[k];
            }
            if (in.rotation[0]) {
                norm=0;
                for (size_t k=0;k<4;++k) {
                    next.rotation[k]=eval(in.rotation[k]);
                    norm+=next.rotation[k]*next.rotation[k];
                }
            }
            if (!std::isfinite(length) || !std::isfinite(norm) || norm<1e-6f) return false;
            length=std::sqrt(length);
            if (const auto limit=state.nodes[i].limit();length>limit) for (auto &v:next.offset) v*=limit/length;
            norm=std::sqrt(norm);
            for (auto &v:next.rotation) v/=norm;
            return next.active=true;
        });
        if (!usable) next={};
        if (next==state.nodeValues[i]) continue;
        state.nodeValues[i]=next;
        changed=true;
    }
    if (changed) ++state.nodeRevision;

    changed=false;
    for (size_t i=0;i<state.boneRules.size();++i) {
        const auto &in=program.boneRuleInputs[i];
        EngineBoneRuleValue next{1};
        next.active=guarded([&] {
            if (in.active && eval(in.active)==0) return false;
            if (in.strength) next.strength=eval(in.strength);
            return std::isfinite(next.strength) && next.strength!=0;
        });
        if (!next.active) next={};
        next.strength=std::clamp(next.strength,-10.f,10.f);
        if (next==state.boneRuleValues[i]) continue;
        state.boneRuleValues[i]=next;
        changed=true;
    }
    if (changed) ++state.boneRuleRevision;

    changed=false;
    for (size_t i=0;i<state.materials.size();++i) {
        const auto &in=program.materialInputs[i];
        const auto &properties=state.materials[i].properties;
        auto &current=state.materialValues[i];
        materialValues.assign(in.values.size(),{});
        const bool active=guarded([&] {
            if (in.active && eval(in.active)==0) return false;
            for (size_t p=0;p<properties.size();++p) {
                auto &out=materialValues[p];
                for (unsigned k=0;k<properties[p].components();++k) {
                    out[k]=eval(in.values[p][k]);
                    if (!std::isfinite(out[k])) return false;
                }
                // Switches and queues only differ by what they come to.
                if (properties[p].switches()) out[0]=out[0]>.5f?1.f:0.f;
                else if (properties[p].kind==EngineMaterial::Property::Queue) out[0]=std::clamp(std::round(out[0]),-1.f,5000.f);
            }
            return true;
        });
        if (!active) materialValues.assign(in.values.size(),{});
        if (active==current.active && materialValues==current.values) continue;
        current.active=active;
        current.values.swap(materialValues);
        changed=true;
    }
    if (changed) ++state.materialRevision;

    changed=false;
    for (size_t i=0;i<state.effects.size();++i) {
        const auto &in=program.effectInputs[i];
        EngineEffectValue next;
        next.active=guarded([&] {
            if (eval(in.active)==0) return false;
            if (in.offset[0]) for (size_t k=0;k<3;++k) {
                next.offset[k]=eval(in.offset[k]);
                if (!std::isfinite(next.offset[k])) return false;
                next.offset[k]=std::clamp(next.offset[k],-10.f,10.f);
            }
            return true;
        });
        if (!next.active) next={};
        if (next==state.effectValues[i]) continue;
        state.effectValues[i]=next;
        changed=true;
    }
    if (changed) ++state.effectRevision;
}
} // namespace ef::script
