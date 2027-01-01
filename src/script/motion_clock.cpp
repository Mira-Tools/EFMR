#include "compiler/compiler.h"
#include "vm/machine.h"
#include <algorithm>

namespace ef::script {
// [NativeMotionClock...]: the time of the performance on stage, for props,
// shapes and materials that move along with it.
void Compiler::load_motion_clock(const Section &section) {
    Program::MotionClock clock;
    clock.source={sourceFile,section.header};
    std::unordered_set<string> keys;
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate motion clock setting"};
        if (key=="set") {clock.set=lower(value);continue;}
        if (value.size()<2 || value[0]!='$' || value.find_first_of("\\ \t!+-*/%<>|&^=,()[]~")!=string::npos)
            throw Fault{"expected local motion clock variable"};
        const auto id=resolve(lower(value));
        if (key=="active") clock.active=id;
        else if (key=="time") clock.time=id;
        else if (key=="phase") clock.phase=id;
        else throw Fault{"unknown motion clock setting"};
    }
    if (!clock.active && !clock.time && !clock.phase) throw Fault{"motion clock requires active, time or phase"};
    program.stats.features.motionClock=true;
    program.motionClocks.push_back(std::move(clock));
}
void Machine::update_motion_clocks() {
    const auto &stage=frame.performance;
    const auto id=stage.active?lower(string(stage.id)):string{};
    for (const auto &clock:program.motionClocks) {
        const bool on=stage.active && (clock.set.empty() || clock.set==id);
        const auto publish=[&](Id to,double value) {if (to && !program.symbols[to].persist) program.symbols[to].val=float(value);};
        publish(clock.active,on);
        publish(clock.time,on?stage.time:0);
        publish(clock.phase,on && stage.length>0?std::clamp(stage.time/stage.length,0.,1.):0);
    }
}
} // namespace ef::script
