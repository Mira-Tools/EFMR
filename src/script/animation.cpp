#include "compiler/compiler.h"
#include "vm/machine.h"
#include <algorithm>
#include <cmath>
#include <map>

namespace ef::script {
namespace {
string filename(const File &file) {
    return file.path.substr(file.path.find_last_of("\\/")+1);
}

void stop(Animation &a) {
    a.stopped=a.paused=true;
    a.finished=false;
    a.seconds=a.frame=0;
}

void advance(Animation &a,const AnimationDriver &driver,double elapsed) {
    if (!driver.duration || !a.speed || !std::isfinite(elapsed)) return;
    const auto duration=driver.duration;
    const auto step=elapsed*a.speed;
    a.frame+=a.speed;
    if (step<duration-a.seconds) a.seconds+=step;
    else if (driver.playback==AnimationDriver::Loop)
        a.seconds=std::fmod(a.seconds+std::fmod(step,duration),duration);
    else if (driver.playback==AnimationDriver::Once) {
        a.seconds=duration;
        a.finished=a.paused=true;
    } else stop(a);
}
}

// Only bind scalar reads from this Mod's expressions. A separate symbol for
// each source keeps framework time, key delays and the other scripts live.
void Compiler::script_clock(const File &file,size_t firstExpression) {
    Program::AnimationClock clock;
    for (size_t i=firstExpression;i<program.exprs.size();++i) {
        auto &e=program.exprs[i];
        if (e.op!=Code::Value) continue;
        const auto &name=program.symbols[e.a].name;
        if (name!="time" && name!="frame_number") continue;
        auto &id=name=="time"?clock.seconds:clock.frame;
        if (!id) {
            id=Id(program.symbols.size());
            program.symbols.push_back("#animation."+name);
        }
        e.a=id;
    }
    if (!clock.seconds && !clock.frame) return;
    clock.original=true;
    auto &row=program.animations.emplace_back(Animation{file.ns,file.path,filename(file)});
    row.frame=1; // Machine::frameNo before the first present.
    program.animationClocks.push_back(clock);
    publish_animation(program,program.animations.size()-1);
}

void Machine::update_animations() {
    for (size_t i=0;i<program.animations.size();++i) {
        auto &a=program.animations[i];
        auto &clock=program.animationClocks[i];
        if (clock.original) {
            a.seconds=frame.time;
            a.frame=frameNo;
        } else if (a.active && !a.paused && clock.previous) {
            const auto step=std::max(0.0,double(frame.time)-*clock.previous);
            if (clock.driver) advance(a,program.animationDrivers[clock.driver-1],step);
            else {
                a.seconds+=step*a.speed;
                a.frame+=a.speed;
            }
        }
        clock.previous=frame.time;
        publish_animation(program,i);
    }
}

void Machine::inherit_animations(const Machine &previous) {
    const auto &old=previous.program;
    if (program.animations.empty() || old.animations.empty()) {
        // Baselines can depend on constants and the user's saved values.
        for (size_t i=0;i<program.animations.size();++i)
            if (program.animations[i].driven) publish_animation(program,i);
        sample_curves(program);
        return;
    }
    // Load order can change while the new scripts are being prepared.
    std::map<std::pair<SV,SV>,size_t> byName;
    for (size_t i=0;i<old.animations.size();++i) {
        const auto &a=old.animations[i];
        byName.emplace(std::pair<SV,SV>{a.source,a.name},i);
    }
    std::map<SV,size_t> selected;
    for (size_t i=0;i<program.animations.size();++i) {
        auto &a=program.animations[i];
        auto found=byName.find({a.source,a.name});
        if (found==byName.end()) continue;
        const auto j=found->second;
        const auto &prior=old.animations[j];
        if (prior.group!=a.group || old.animationClocks[j].original || prior.driven!=a.driven) continue;
        if (a.driven) {
            const auto &before=old.animationDrivers[old.animationClocks[j].driver-1];
            const auto &after=program.animationDrivers[program.animationClocks[i].driver-1];
            if (before.playback!=after.playback) continue;
            a.seconds=before.duration?(prior.seconds/before.duration)*after.duration:0;
            a.stopped=prior.stopped;
            a.finished=prior.finished;
        } else a.seconds=prior.seconds;
        a.paused=prior.paused;
        a.speed=prior.speed;
        a.frame=prior.frame;
        program.animationClocks[i].original=false;
        if (prior.active && !a.group.empty()) selected[a.group]=i;
    }
    for (size_t i=0;i<program.animations.size();++i) {
        auto &a=program.animations[i];
        if (auto it=selected.find(a.group);it!=selected.end()) a.active=it->second==i;
        publish_animation(program,i);
    }
    sample_curves(program);
}
} // namespace ef::script

namespace ef {
std::span<const Animation> Scripts::animations() const {return impl->program.animations;}

bool Scripts::play_animation(u32 index) {
    auto &p=impl->program;
    if (index>=p.animations.size()) return false;
    auto &a=p.animations[index];
    const bool activating=!a.active;
    if (activating) {
        for (size_t i=0;i<p.animations.size();++i) {
            auto &other=p.animations[i];
            if (!other.active || other.group!=a.group) continue;
            other.active=false;
            script::publish_animation(p,i);
        }
        a.active=true;
    }
    if (a.finished || a.stopped) {
        a.seconds=a.frame=0;
        a.stopped=a.finished=false;
        p.animationClocks[index].previous.reset();
    }
    a.paused=false;
    if (activating || a.driven) {
        script::publish_animation(p,index);
        script::sample_curves(p);
    }
    return true;
}

bool Scripts::stop_animation(u32 index) {
    auto &p=impl->program;
    if (index>=p.animations.size() || !p.animations[index].driven) return false;
    script::stop(p.animations[index]);
    script::publish_animation(p,index);
    script::sample_curves(p);
    return true;
}

bool Scripts::pause_animation(u32 index,bool paused) {
    auto &p=impl->program;
    if (index>=p.animations.size() || !p.animations[index].active) return false;
    const auto &a=p.animations[index];
    if (a.stopped || a.finished) return !paused && play_animation(index);
    p.animations[index].paused=paused;
    if (paused) p.animationClocks[index].original=false;
    return true;
}

bool Scripts::speed_animation(u32 index,float speed) {
    auto &p=impl->program;
    if (index>=p.animations.size() || !(speed>=.1f && speed<=4.f)) return false;
    p.animations[index].speed=speed;
    if (speed!=1) p.animationClocks[index].original=false;
    return true;
}
} // namespace ef
