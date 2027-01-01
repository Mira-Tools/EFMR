#include "dash_state.h"
#include <algorithm>
#include <cstdio>

namespace ef::dash {
namespace {
constexpr size_t reasons=size_t(Release::Count);
struct Row {std::string_view name;float fade;};
constexpr float swift=.12f,soft=.25f;
constexpr std::array<Row,reasons> rows{{
    {"none",0},{"switched off",soft},{"another module",0},{"scene",0},{"model gone",0},{"another character",0},{"hidden",0},
    {"dead",swift},{"hit",swift},{"skill",swift},{"action",swift},{"jump",swift},{"fall",swift},{"teleport",0},
    {"ended by the game",swift},{"key released",soft},{"out of energy",soft},{"no longer sprinting",soft},{"dashed again",soft},
    {"turn",swift},{"climb",swift},{"unknown",swift},{"failed",0}}};

// Steps at the start set the scene, later ones lead out of it.
constexpr float opening=.6f;
// The body prepares for its end before the first step of it.
constexpr float lead=.25f;
// Without any step that tells, and in any case.
constexpr float usual=.6f,utmost=.8f;

// Checked against what the game's own description of the dash was found to
// hold (docs/dash.md).
struct Known {std::string_view character;bool good;std::string_view why;};
constexpr Known known[]={
    {"chr_0013_aglina",true,""},
    {"chr_0036_jsspsi",false,"rides on animals that the game takes away with the dash"},
};
}
std::string_view release_name(Release reason) {return rows[size_t(reason)].name;}
float fade_of(Release reason) {return rows[size_t(reason)].fade;}

Release judge(const Facts &f) {
    using enum Release;
    if (!f.wanted) return Off;
    if (f.yielded) return Yielded;
    if (f.scene) return Scene;
    if (!f.exists) return Gone;
    if (!f.leads) return Switched;
    if (!f.shown) return Hidden;
    if (!f.alive) return Dead;
    if (f.hit || f.stunned) return Hit;
    if (f.skill) return Skill;
    if (f.action) return Action;
    // MovementComponent.MoveMode. Only walking on the ground and the dash
    // itself go on.
    switch (f.mode) {
    case 1:case 20:break;
    case 3:case 4:case 5:case 27:case 41:return Jump;
    case 2:case 15:case 19:return Fall;
    case 8:return Teleport;
    case 16:return Hit;
    case 25:return Skill;
    case 21:case 22:return Turn;
    case 17:return Climb;
    default:return Unknown;
    }
    if (f.teleported) return Teleport;
    if (f.ended) return Ended;
    if (!f.pressed) return KeyUp;
    if (f.exhausted) return Exhausted;
    if (!f.sprinting || !f.moving) return Stopped;
    if (f.again) return Again;
    // On the way into the special dash the animator still shows what was
    // before it.
    if (f.next==Facts::Special) return None;
    if (f.now==Facts::Dash || f.next==Facts::Dash) return Again;
    // The special dash and what the game lets follow when its clip is over.
    const auto stays=[](Facts::Motion m) {return m==Facts::Special || m==Facts::Sprint;};
    if (!stays(f.now) || (f.next!=Facts::Nothing && !stays(f.next))) return Unknown;
    return None;
}
bool teleported(float metres,float seconds) {return metres>3+30*std::max(seconds,0.f);}

Content understand(std::span<const Action> actions,float length) {
    Content out;
    const auto refuse=[&](std::string why) {if (out.blocker.empty()) out.blocker=std::move(why);};
    float first=length*usual+lead;
    bool told{};
    for (const auto &a:actions) {
        if (a.kind==Action::Harmless) continue;
        if (a.kind==Action::Other) {refuse("has "+a.name);continue;}
        // Its time is not known before it happens.
        if (a.event) {refuse("waits for an event of the animation");continue;}
        if (a.delay<opening) {
            if (a.kind==Action::Material && a.onProp) refuse("changes the surface of a prop");
            continue;
        }
        if (a.kind==Action::MoveProp) continue;
        first=told?std::min(first,a.delay):a.delay;
        told=true;
    }
    out.ending=std::min(first-lead,length*utmost);
    if (out.ending<settled+shortestLoop) refuse("is too short to repeat");
    for (const auto &a:actions) if ((a.kind==Action::ShowPart || a.kind==Action::HidePart) && !a.event && !out.late(a.delay)) {
        const auto it=std::find_if(out.parts.begin(),out.parts.end(),[&](const auto &p) {return p.first==a.index;});
        if (it==out.parts.end()) out.parts.emplace_back(a.index,a.kind==Action::ShowPart);
        else it->second=a.kind==Action::ShowPart;
    }
    return out;
}

std::string_view support_name(Support support) {
    constexpr std::string_view names[]={"none","looping","unseen","no","untested","verified"};
    return names[size_t(support)];
}
Verdict verdict(std::string_view character,bool special,bool loops,const Content *content) {
    if (!special) return {Support::None,"no special dash"};
    if (loops) return {Support::Looping,"the game repeats it itself"};
    const auto it=std::find_if(std::begin(known),std::end(known),[&](const Known &k) {return k.character==character;});
    const bool listed=it!=std::end(known);
    if (listed && !it->good) return {Support::No,std::string(it->why)};
    if (content && !content->blocker.empty()) return {Support::No,content->blocker};
    if (listed) return {Support::Verified,{}};
    return content?Verdict{Support::Untested,{}}:Verdict{Support::Unseen,"has to dash once first"};
}
bool goes_on(const Settings &settings,std::string_view character,Support support) {
    if (!settings.active() || (support!=Support::Verified && support!=Support::Untested)) return false;
    return settings.says(character).value_or(support==Support::Verified);
}

void Energy::sample(bool held,float since,float before,float now,float most,float seconds) {
    auto &side=sides[held];
    // A dash costs one. Nothing else takes energy away.
    if (now<before-.5f) {
        ++side.costs;
        side.paid+=before-now;
        return;
    }
    if (before>=most-1e-4f || !(seconds>0) || !(since>=0)) return;
    const auto at=size_t(since);
    if (at>=Seconds) return;
    side.by[at].time+=seconds;
    side.by[at].gain+=now-before;
}
std::string Energy::rates(bool held) const {
    std::string out;
    char text[48];
    for (size_t i=0;i<Seconds;++i) {
        const auto &b=sides[held].by[i];
        // Less than this is noise.
        if (b.time<.1) continue;
        std::snprintf(text,sizeof text,"%s%zus %+.3f",out.empty()?"":" ",i,b.gain/b.time);
        out+=text;
    }
    return out;
}
}
