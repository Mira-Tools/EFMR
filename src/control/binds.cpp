#include "binds.h"
#include "protocol.h"
#include "game/camera_settings.h"
#include "game/dance_settings.h"
#include "script/key_latch.h"
#include "script/syntax.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <ostream>
#include <utility>
#include <windows.h>

namespace ef::control {
namespace {
using script::lower;
using script::trimmed;
constexpr const char *fileName="efmr-binds.ini";
constexpr size_t maxBytes=65536,maxBinds=128;
// Seconds until a held slider key repeats, and between repeats.
constexpr float firstRepeat=0.4f,nextRepeat=0.05f;
constexpr std::string_view modifiers[]={"ctrl","shift","alt"};

std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> out;
    constexpr std::string_view blank=" \t";
    for (size_t at=text.find_first_not_of(blank);at!=text.npos;) {
        const auto end=text.find_first_of(blank,at);
        out.push_back(text.substr(at,end==text.npos?end:end-at));
        at=text.find_first_not_of(blank,end);
    }
    return out;
}

// Modifiers in any order, then one key.
bool read_chord(std::string_view text,Bind &bind) {
    const auto tokens=words(text);
    if (tokens.empty() || !shortcut_key(tokens.back())) return false;
    std::array<bool,std::size(modifiers)> used{};
    for (size_t i=0;i+1<tokens.size();++i) {
        const auto m=std::find(std::begin(modifiers),std::end(modifiers),tokens[i])-std::begin(modifiers);
        if (m==std::ssize(modifiers) || std::exchange(used[size_t(m)],true)) return false;
    }
    bind.key=tokens.back();
    for (size_t i=0;i<used.size();++i) {
        if (used[i]) bind.chord.append(modifiers[i]).append(" ");
        bind.pressed.append(used[i]?"":"no_").append(modifiers[i]).append(" ");
    }
    bind.chord+=bind.key;
    bind.pressed+=bind.key;
    return true;
}

bool read_action(std::string_view text,Bind &bind) {
    const auto tokens=words(text);
    const auto name=tokens.empty()?std::string_view{}:tokens[0];
    if (name=="play" || name=="stop" || name=="toggle") {
        bind.kind=name=="play"?Bind::Play:name=="stop"?Bind::Stop:Bind::Toggle;
        if (tokens.size()!=1) return false;
        bind.action=name;
        return true;
    }
    if ((name!="button" && name!="slider") || tokens.size()<2) return false;
    const auto id=tokens[1];
    const auto [end,ec]=std::from_chars(id.data(),id.data()+id.size(),bind.control);
    if (ec!=std::errc{} || end!=id.data()+id.size() || !bind.control) return false;
    if (name=="button") {
        bind.kind=Bind::Button;
        bind.secondary=tokens.size()==3 && tokens[2]=="secondary";
        if (tokens.size()!=(bind.secondary?3u:2u)) return false;
    } else {
        bind.kind=Bind::Slider;
        // from_chars takes no plus sign, and the direction must be written.
        if (tokens.size()!=3 || (tokens[2][0]!='+' && tokens[2][0]!='-')) return false;
        const auto size=tokens[2].substr(1);
        const auto [stop,error]=std::from_chars(size.data(),size.data()+size.size(),bind.step);
        if (error!=std::errc{} || stop!=size.data()+size.size() || !std::isfinite(bind.step) || !(bind.step>0)) return false;
        if (tokens[2][0]=='-') bind.step=-bind.step;
    }
    for (const auto token:tokens) bind.action.append(bind.action.empty()?"":" ").append(token);
    return true;
}
}

BindFile parse_binds(std::string_view text) {
    BindFile out;
    if (text.size()>maxBytes || text.find('\0')!=text.npos ||
        (!text.empty() && !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0))) {
        out.wrong=1;
        return out;
    }
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    size_t number=0;
    bool section=false;
    auto wrong=[&] {return BindFile{{},number};};
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=trimmed(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        ++number;
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (!section) {
            if (line!="[binds]") return wrong();
            section=true;
            continue;
        }
        // Folder names may hold commas and equal signs: the chord ends at the
        // first equal sign, and the section and action are the last two parts.
        const auto eq=line.find('=');
        if (eq==line.npos) return wrong();
        const auto value=line.substr(eq+1);
        const auto second=value.rfind(',');
        const auto first=second==value.npos || !second?value.npos:value.rfind(',',second-1);
        if (first==value.npos) return wrong();
        Bind bind;
        bind.source=lower(std::string(trimmed(value.substr(0,first))));
        std::replace(bind.source.begin(),bind.source.end(),'/','\\');
        bind.section=lower(std::string(trimmed(value.substr(first+1,second-first-1))));
        if (!read_chord(lower(std::string(line.substr(0,eq))),bind) ||
            !read_action(lower(std::string(value.substr(second+1))),bind) || bind.source.empty() || bind.section.empty() ||
            out.binds.size()==maxBinds ||
            std::any_of(out.binds.begin(),out.binds.end(),[&](const Bind &b) {return b.chord==bind.chord;})) return wrong();
        out.binds.push_back(std::move(bind));
    }
    return out;
}

void Binds::configure(const std::filesystem::path &base,const Scripts &scripts,const camera::Settings &cam,
                      const dance::Settings &motion,bool hunting,std::ostream &log) {
    queue.clear();
    owners.clear();
    primed=false;
    std::error_code ec;
    const auto file=base/fileName;
    if (!std::filesystem::exists(file,ec) && !ec) binds.clear();
    else {
        std::string bytes(maxBytes+1,'\0');
        std::ifstream in(file,std::ios::binary);
        in.read(bytes.data(),std::streamsize(bytes.size()));
        const bool whole=in.eof() && !in.bad();
        bytes.resize(size_t(in.gcount()));
        auto read=whole?parse_binds(bytes):BindFile{{},1};
        if (read.wrong) log<<"User shortcuts unrecognised at line "<<read.wrong<<", keeping previous selection\n";
        else binds=std::move(read.binds);
    }
    if (binds.empty()) return;
    const auto &o=scripts.options();
    for (auto &b:binds) {
        b.press=Bind::Waiting;
        b.claim.reset();
        b.row.clear();
        const bool menu=b.kind>=Bind::Button;
        b.target=menu?scripts.menu_at(b.source,b.section,b.control,b.kind==Bind::Slider):
                      scripts.animation_at(b.source,b.section);
        // Everything else that uses the key comes first. The order matches
        // the one in which the others give way to each other.
        const bool bare=b.chord==b.key,ctrl=b.chord.starts_with("ctrl ");
        auto capture=[&](std::string_view chord) {
            return hunting && (chord.starts_with("ctrl ")?ctrl && chord.substr(5)==b.key:bare && chord==b.key);
        };
        if (bare && b.key==o.reloadKey) b.row="framework:reload";
        else if ((b.claim=scripts.chord_owner(b.chord))) {}
        else if (bare && b.key==o.hudKey) b.row="framework:hud_key";
        else if (bare && b.key==o.modsKey) b.row="framework:mods_key";
        else if (bare && b.key==o.outlineKey) b.row="framework:outline_key";
        else if (bare && b.key==o.perfKey) b.row="framework:perf_key";
        else if (bare && b.key==o.phoneKey) b.row="framework:phone_layout_key";
        else if (capture(o.captureKey)) b.row="framework:capture";
        else if (capture(o.skipKey)) b.row="framework:skip";
        else if (bare && cam.free_camera()) {
            const auto k=std::find(cam.keys.begin(),cam.keys.end(),input_code(b.key))-cam.keys.begin();
            if (k<std::ssize(cam.keys)) b.row="camera:"+std::string(camera::actionNames[k]);
        }
        if (!b.claim && b.row.empty() && bare) {
            const auto k=std::find(motion.keys.begin(),motion.keys.end(),input_code(b.key))-motion.keys.begin();
            if (k<std::ssize(motion.keys)) b.row="motion:"+std::string(dance::keyNames[k]);
        }
        const std::string_view result=!b.target?"target not found":b.active()?"ready":"conflict";
        log<<"User shortcut "<<result<<" key="<<b.chord<<" action="<<b.action<<" section="<<b.section<<" source="<<b.source;
        if (b.claim) log<<" with="<<(b.claim->binding?"menu ":"script key ")<<b.claim->index;
        else if (!b.row.empty()) log<<" with="<<b.row;
        log<<'\n';
    }
}

void Binds::act(size_t index,Scripts &scripts,std::ostream *log) {
    auto &b=binds[index];
    if (b.kind>=Bind::Button) {
        // A slider that is still waiting for its frame takes one step only.
        if (std::find(owners.begin(),owners.end(),index)!=owners.end()) return;
        ControlAction action{b.kind==Bind::Slider?ControlAction::Slider:ControlAction::Button,*b.target,b.control,b.secondary};
        if (b.kind==Bind::Slider) {
            const auto now=scripts.slider(*b.target,b.control);
            if (!now) return;
            action.value=std::clamp(now->value+b.step,now->low,now->high);
            if (action.value==now->value) return;
        }
        queue.push_back(action);
        owners.push_back(index);
        return;
    }
    Request request;
    request.target=*b.target;
    request.command=b.kind==Bind::Stop?Command::Stop:Command::Play;
    if (b.kind==Bind::Toggle) {
        // Drivers stop at their manual value. Other tracks can only pause.
        const auto &a=scripts.animations()[*b.target];
        if (a.active && !a.paused && !a.stopped && !a.finished) request.command=a.driven?Command::Stop:Command::Pause;
    }
    const auto error=animate(scripts,request);
    if (log) *log<<"User shortcut key="<<b.chord<<' '<<command_name(request.command)<<" result="
                 <<(error==Error::None?"ok":error_name(error))<<'\n';
}

void Binds::sample(const Frame &frame,Scripts &scripts,std::ostream *log) {
    if (binds.empty()) return;
    if (!frame.focused || !frame.pressed) {
        primed=false;
        queue.clear();
        owners.clear();
        return;
    }
    for (size_t i=0;i<binds.size();++i) {
        auto &b=binds[i];
        if (!b.active()) continue;
        const bool down=frame.pressed(b.key),chord=frame.pressed(b.pressed);
        // The key reader starts to watch a key when it is first asked for it.
        // The answer in that frame says nothing about a key already held.
        if (!primed) {b.press=Bind::Waiting;continue;}
        if (!down) {b.press=Bind::Up;continue;}
        if (b.press==Bind::Up) {
            // The modifiers have to be down first, as for every shortcut.
            b.press=chord?Bind::Down:Bind::Waiting;
            if (!chord) continue;
            b.repeat=frame.time+firstRepeat;
        } else {
            if (b.press!=Bind::Down || b.kind!=Bind::Slider || !chord || frame.time<b.repeat) continue;
            b.repeat=frame.time+nextRepeat;
        }
        act(i,scripts,log);
    }
    primed=true;
}

void Binds::finish(std::span<const ControlAction> done,std::ostream *log) {
    size_t kept=0;
    for (size_t i=0;i<queue.size();++i) {
        const auto outcome=i<done.size()?done[i].outcome:ControlAction::Pending;
        if (outcome==ControlAction::Pending) {
            queue[kept]=queue[i];
            owners[kept++]=owners[i];
            continue;
        }
        const auto error=outcome_error(outcome);
        if (log) *log<<"User shortcut key="<<binds[owners[i]].chord<<' '<<binds[owners[i]].action<<" result="
                     <<(error==Error::None?"ok":error_name(error))<<'\n';
    }
    queue.resize(kept);
    owners.resize(kept);
}
}
