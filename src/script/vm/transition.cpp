#include "machine.h"
#include <cmath>

namespace ef::script {
// A front between two points of the mesh at rest. Everything in front of
// the plane stays, the edge lights up next to it. At 0 and 1 the plane and
// its light are past the two points, so nothing is cut.
bool Machine::dissolve_rows(DrawEdits &edits,float front,bool behind,std::array<float,3> from,std::array<float,3> to,
                            float edge,std::array<float,3> light) {
    std::array<float,3> along{to[0]-from[0],to[1]-from[1],to[2]-from[2]};
    const float length=std::hypot(along[0],along[1],along[2]);
    if (!std::isfinite(front) || !std::isfinite(edge) || !std::isfinite(length) || length<1e-5f) return false;
    edge=std::max(edge,0.f);
    float start=0;
    for (size_t i=0;i<3;++i) {
        along[i]/=length;
        start+=from[i]*along[i];
    }
    // The comparison keeps what lies exactly on the front in both layers.
    const float sign=behind?-1.f:1.f;
    const float plane=start-edge+std::clamp(front,0.f,1.f)*(length+2*edge);
    edits.rows[DrawEdits::Plane]={sign*along[0],sign*along[1],sign*along[2],sign*plane};
    edits.rows[DrawEdits::Edge]={light[0],light[1],light[2],edge};
    edits.dissolve=true;
    edits.edge=edge>0 && (light[0]!=0 || light[1]!=0 || light[2]!=0);
    return std::isfinite(plane) && std::isfinite(light[0]+light[1]+light[2]);
}

void Machine::dissolve(const Instruction &i) {
    if (!input) throw Fault{"material outside a draw"};
    auto next=native && native->edits?*native->edits:DrawEdits{};
    next.dissolve=next.edge=false;
    next.rows[DrawEdits::Plane]=next.rows[DrawEdits::Edge]={};
    if (i.a) {
        std::array<float,11> v{};
        for (size_t k=0;k<i.c;++k) v[k]=eval(program.args[i.b+k/5][k%5]);
        // A whole part needs no program of its own.
        if (!(v[0]<=0) && !dissolve_rows(next,v[0],false,{v[1],v[2],v[3]},{v[4],v[5],v[6]},v[7],{v[8],v[9],v[10]}))
            throw Fault{"invalid dissolve"};
    }
    if (!native) native.emplace();
    native->edits=next==DrawEdits{}?nullptr:std::make_shared<const DrawEdits>(next);
}

void Machine::update_transitions() {
    sweeps.resize(program.transitions.size());
    std::vector<float> values;
    for (size_t i=0;i<sweeps.size();++i) {
        const auto &rule=program.transitions[i];
        auto &state=sweeps[i];
        auto &sweep=state.sweep;
        const auto vector=[&](const std::array<Id,3> &in) {
            std::array<float,3> out{};
            if (in[0]) for (size_t k=0;k<3;++k) out[k]=eval(in[k]);
            return out;
        };
        try {
            values.clear();
            for (const auto id:rule.watch) values.push_back(read(id));
            const float duration=eval(rule.duration);
            sweep.update(values,frame.time,std::isfinite(duration)?duration:0,!rule.enabled || eval(rule.enabled)!=0);
            const auto from=vector(rule.from),to=vector(rule.to),light=vector(rule.light);
            const float edge=rule.edge?eval(rule.edge):0;
            // The current parts first. On the way out they are the ones
            // that the front has passed.
            for (const bool leaving:{false,true}) {
                DrawEdits layer;
                layer.leaving=leaving;
                if (!dissolve_rows(layer,sweep.front(),leaving==sweep.returning(),from,to,edge,light)) throw Fault{"invalid transition"};
                auto &kept=state.layers[leaving];
                if (!kept || *kept!=layer) kept=std::make_shared<const DrawEdits>(layer);
            }
        } catch (const Fault &e) {
            record_fault(e.what);
            sweep.stop();
        }
        const auto publish=[&](Id to,float value) {if (to && !program.symbols[to].persist) program.symbols[to].val=value;};
        publish(rule.active,sweep.running());
        publish(rule.progress,sweep.running()?sweep.front():0);
    }
}

void Machine::run_transition(const Instruction &i,unsigned depth) {
    const auto found=program.transitionIds.find(i.a);
    if (found==program.transitionIds.end()) throw Fault{"missing transition"};
    if (!out) throw Fault{"transition outside a draw"};
    // Inside of a running one the parts only change, they do not sweep.
    // No present before the first draw: nothing can be changing.
    if (layer || found->second>=sweeps.size()) return run(i.b,depth+1);
    struct Scope {
        std::shared_ptr<const DrawEdits> &layer,&upcoming,before=upcoming;
        ~Scope() {layer.reset();upcoming=std::move(before);}
    } scope{layer,upcoming};
    const auto &rule=program.transitions[found->second];
    const auto &state=sweeps[found->second];
    if (!state.sweep.running()) {
        upcoming=state.layers[0];
        return run(i.b,depth+1);
    }
    for (const bool leaving:{true,false}) {
        struct Values {
            Machine &vm;
            std::span<const Id> ids;
            std::array<float,32> current{};
            ~Values() {for (size_t k=0;k<ids.size();++k) vm.program.symbols[ids[k]].val=current[k];}
        } values{*this,leaving?std::span<const Id>(rule.watch):std::span<const Id>{}};
        const auto before=state.sweep.leaving();
        for (size_t k=0;k<values.ids.size();++k) {
            // A rollback of this draw has to find the value of the frame.
            remember_value(values.ids[k]);
            values.current[k]=program.symbols[values.ids[k]].val;
            program.symbols[values.ids[k]].val=before[k];
        }
        layer=state.layers[leaving];
        aborted=false; // an abort ends its own pass
        run(i.b,depth+1);
    }
}
} // namespace ef::script
