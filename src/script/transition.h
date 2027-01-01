#pragma once
#include "symbols.h"
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

namespace ef::script {
// A change of outfit that sweeps through the mesh: how far the front is,
// and which values the parts on its other side still use. Two layers at
// most, whatever happens in between, and always gone after one duration.
class Sweep {
    std::vector<float> now,before;
    double last{};
    float at{};
    bool known{},moving{},backwards{};
    uint64_t count{};
public:
    static constexpr float shortest=.05f,longest=2;
    bool running() const {return moving;}
    // Between 0 and 1 along the direction of the sweep.
    float front() const {return at;}
    // The current values show behind the front, or, on the way back, ahead.
    bool returning() const {return backwards;}
    std::span<const float> leaving() const {return before;}
    uint64_t started() const {return count;}
    void stop() {moving=backwards=false;at=0;}
    void update(std::span<const float> values,double time,float duration,bool enabled=true) {
        const double step=std::max(0.,time-last);
        last=time;
        const bool changed=known && !std::equal(now.begin(),now.end(),values.begin(),values.end());
        if (!known || !enabled) {
            // The first look, or a change that should show at once.
            known=true;
            now.assign(values.begin(),values.end());
            stop();
            return;
        }
        if (moving) {
            const auto share=float(step/std::clamp(duration,shortest,longest));
            at+=backwards?-share:share;
            if (!(at>0 && at<1)) stop();
        }
        if (!changed) return;
        if (!moving) {
            before=now;
            moving=true;
            at=0;
            ++count;
        } else if (std::equal(before.begin(),before.end(),values.begin(),values.end())) {
            // Back to what is leaving: the front turns around where it is.
            before=now;
            backwards=!backwards;
        }
        // Any other value takes over the side of the new parts at once. A
        // third layer would have to fade as well and be left behind.
        now.assign(values.begin(),values.end());
    }
};

// Expressions of a [NativeTransition...] section. Zero for an omitted one.
struct TransitionRule {
    std::string source,section;
    std::vector<Id> watch;
    std::array<Id,3> from{},to{},light{};
    Id duration{},edge{},enabled{};
    Id active{},progress{}; // outputs
};
}
