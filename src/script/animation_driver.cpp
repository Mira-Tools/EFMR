#include "animation_driver.h"
#include "compiler/compiler.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace ef::script {
namespace {
float scalar(SV s) {
    float value{};
    const auto end=s.data()+s.size();
    const auto result=std::from_chars(s.data(),end,value);
    if (result.ec!=std::errc{} || result.ptr!=end || !std::isfinite(value)) throw Fault{"invalid animation number"};
    return value;
}

// The endpoint belongs to a completed once track. Loop tracks only reach
// [0,1). Quantize the phase before computing jitter so reloads agree.
double waveform(AnimationDriver::Wave wave,double phase) {
    switch (wave) {
    case AnimationDriver::Pingpong:return 1-std::abs(2*phase-1);
    case AnimationDriver::Sine:return (1-std::cos(2*std::numbers::pi*phase))*.5;
    case AnimationDriver::Step:return phase>=.5;
    case AnimationDriver::Jitter: {
        const double cell=std::min(63.,std::floor(phase*64));
        const double sample=43758.5453*std::sin(12.9898*cell);
        return sample-std::floor(sample);
    }
    case AnimationDriver::Sawtooth:return phase;
    }
    return 0;
}

void output(Program &p,Id id,float value) {
    if (id && !p.symbols[id].persist) p.symbols[id].val=value;
}
}

static void load_curve(Program &program,const Section &section,u32 &sourceLine,auto variable);

void Compiler::load_animation(const File &file,const Section &section) {
    auto variable=[&](const string &value,bool input=false) {
        if (value.size()<2 || value[0]!='$' || value.find_first_of("\\ \t!+-*/%<>|&^=,()[]~")!=string::npos)
            throw Fault{"expected local animation variable"};
        auto id=resolve(lower(value));
        if (input) expression(lower(value)); // retain the ordinary read-site diagnosis
        return id;
    };
    if (section.name.starts_with("nativecurve")) return load_curve(program,section,sourceLine,variable);
    Animation row{file.ns,file.path};
    row.section=section.name;
    Program::AnimationClock clock;
    clock.source={sourceFile,section.header};
    AnimationDriver driver;
    std::unordered_set<string> keys;
    for (const auto &line:section.lines) {
        const auto [key,value]=pair_of(line);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate animation setting"};
        if (key=="name") row.name=value;
        else if (key=="group") row.group=lower(value);
        else if (key=="time") clock.seconds=variable(value);
        else if (key=="frame") clock.frame=variable(value);
        else if (key=="active") clock.active=variable(value);
        else {
            row.driven=true;
            const auto text=lower(value);
            if (key=="duration") {
                driver.duration=scalar(value);
                if (driver.duration<=0) throw Fault{"invalid animation duration"};
            } else if (key=="base_frequency") {
                const double hz=scalar(value);
                if (hz<0 || hz>10) throw Fault{"invalid animation frequency"};
                driver.duration=hz?1/hz:0;
            } else if (key=="speed_multiplier") {
                row.speed=scalar(value);
                if (row.speed<0 || row.speed>10) throw Fault{"invalid animation speed"};
            } else if (key=="default_playing") {
                if (text=="false" || text=="0") row.stopped=row.paused=true;
                else if (text!="true" && text!="1") throw Fault{"invalid animation start"};
            } else if (key=="playback") {
                if (text=="loop") driver.playback=AnimationDriver::Loop;
                else if (text=="once") driver.playback=AnimationDriver::Once;
                else if (text=="release") driver.playback=AnimationDriver::Release;
                else throw Fault{"unknown animation playback"};
            } else if (key=="waveform") {
                if (text=="sawtooth") driver.wave=AnimationDriver::Sawtooth;
                else if (text=="pingpong") driver.wave=AnimationDriver::Pingpong;
                else if (text=="sine") driver.wave=AnimationDriver::Sine;
                else if (text=="step") driver.wave=AnimationDriver::Step;
                else if (text=="jitter") driver.wave=AnimationDriver::Jitter;
                else throw Fault{"unknown animation waveform"};
            } else if (key=="range") {
                auto bounds=split(value);
                if (bounds.size()!=2) throw Fault{"invalid animation range"};
                driver.low=scalar(bounds[0]);driver.high=scalar(bounds[1]);
            } else if (key=="baseline") driver.baseline=variable(value,true);
            else if (key=="phase") driver.phase=variable(value);
            else if (key=="value") driver.value=variable(value);
            else if (key=="finished") driver.finished=variable(value);
            else if (key=="playing") driver.playing=variable(value);
            else throw Fault{"unknown animation setting"};
        }
    }
    if (row.driven) {
        if (keys.contains("duration")==keys.contains("base_frequency"))
            throw Fault{"expected one animation duration or frequency"};
        if (!driver.value && (driver.baseline || keys.contains("range") || keys.contains("waveform")))
            throw Fault{"animation waveform requires value"};
        if (!driver.phase && !driver.value && !driver.finished && !driver.playing && !clock.seconds && !clock.frame)
            throw Fault{"expected animation output"};
        program.stats.features.animationDrivers=true;
        program.animationDrivers.push_back(driver);
        clock.driver=Id(program.animationDrivers.size());
    } else if (!clock.seconds && !clock.frame) throw Fault{"animation requires time or frame"};
    if (!row.group.empty() && !clock.active) throw Fault{"animation group requires active"};
    if (row.name.empty()) row.name=section.name.substr(SV("nativeanimation").size());
    if (row.name.empty()) row.name=file.path.substr(file.path.find_last_of("\\/")+1);
    for (const auto &other:program.animations) {
        if (other.source==row.source && other.name==row.name) throw Fault{"duplicate animation name"};
        if (!row.group.empty() && row.group==other.group) row.active=false;
    }
    program.stats.features.animation=true;
    program.animations.push_back(std::move(row));
    program.animationClocks.push_back(clock);
    publish_animation(program,program.animations.size()-1);
}

static void load_curve(Program &program,const Section &section,u32 &sourceLine,auto variable) {
    AnimationCurve curve;
    bool neutral=false;
    std::unordered_set<string> fields;
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || (key!="frame" && !fields.insert(key).second))
            throw Fault{"missing or duplicate curve setting"};
        if (key=="source") curve.source=variable(value,true);
        else if (key=="available_when") curve.available=variable(value,true);
        else if (key=="target") curve.target=variable(value);
        else if (key=="neutral") {
            if (neutral) throw Fault{"duplicate neutral coordinate"};
            curve.neutral=scalar(value);
        } else if (key=="samples") {
            const auto values=split(value);
            if (!curve.points.empty() || values.size()<2 || values.size()>65536)
                throw Fault{"invalid animation samples"};
            curve.points.reserve(values.size());
            for (size_t j=0;j<values.size();++j)
                curve.points.push_back({float(j)/float(values.size()-1),scalar(values[j])});
        } else if (key=="frame") {
            auto args=split(value);
            if (fields.contains("samples") || args.size()!=2 || curve.points.size()>=64)
                throw Fault{"invalid animation frame"};
            AnimationCurve::Point point{scalar(args[0])};
            if (!curve.points.empty() && !(curve.points.back().coordinate<point.coordinate))
                throw Fault{"expected increasing animation coordinates"};
            if (lower(args[1])=="neutral") {
                if (neutral || fields.contains("neutral")) throw Fault{"duplicate neutral coordinate"};
                neutral=true;curve.neutral=point.coordinate;
            } else if (args[1].starts_with('$')) point.weight=variable(args[1]);
            else point.value=scalar(args[1]);
            curve.points.push_back(point);
        } else throw Fault{"unknown curve setting"};
    }
    if (!curve.source || curve.points.size()<2) throw Fault{"incomplete animation curve"};
    if (curve.target) {
        if (neutral || std::any_of(curve.points.begin(),curve.points.end(),[](const auto &p){return p.weight;}))
            throw Fault{"expected scalar curve samples"};
    } else {
        if (!neutral || std::count_if(curve.points.begin(),curve.points.end(),[](const auto &p){return !p.weight;})!=1)
            throw Fault{"expected one neutral and named weight frames"};
    }
    program.stats.features.animationDrivers=true;
    program.animationCurves.push_back(std::move(curve));
}

void publish_animation(Program &p,size_t index) {
    const auto &a=p.animations[index];
    const auto &clock=p.animationClocks[index];
    const bool enabled=a.active && !a.stopped;
    output(p,clock.seconds,float(a.seconds));
    output(p,clock.frame,float(std::floor(a.frame)));
    output(p,clock.active,enabled?1.f:0.f);
    if (!clock.driver) return;
    const auto &d=p.animationDrivers[clock.driver-1];
    const double phase=enabled && d.duration?std::clamp(a.seconds/d.duration,0.,1.):0.;
    output(p,d.phase,float(phase));
    output(p,d.finished,enabled && a.finished?1.f:0.f);
    output(p,d.playing,enabled && !a.paused?1.f:0.f);
    if (!d.value) return;
    const float manual=d.baseline?p.symbols[d.baseline].val:d.low;
    output(p,d.value,enabled?float(std::lerp(double(d.low),double(d.high),waveform(d.wave,phase))):manual);
}

void sample_curves(Program &p) {
    for (const auto &curve:p.animationCurves) {
        const auto &points=curve.points;
        const float raw=p.symbols[curve.source].val;
        const bool available=!curve.available || p.symbols[curve.available].val!=0;
        const auto x=std::clamp(available && std::isfinite(raw)?raw:curve.neutral,
                                points.front().coordinate,points.back().coordinate);
        auto right=std::lower_bound(points.begin()+1,points.end(),x,
            [](const auto &point,float v){return point.coordinate<v;});
        const auto &a=*(right-1),&b=*right;
        const double t=(double(x)-a.coordinate)/(double(b.coordinate)-a.coordinate);
        if (curve.target) output(p,curve.target,float(std::lerp(double(a.value),double(b.value),t)));
        else {
            for (const auto &point:points) output(p,point.weight,0);
            output(p,a.weight,float(1-t));output(p,b.weight,float(t));
        }
    }
}
} // namespace ef::script
