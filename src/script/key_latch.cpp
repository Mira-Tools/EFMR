#include "key_latch.h"
#include "scripts.h"
#include <algorithm>
#include <iterator>
#include <ostream>
#include <windows.h>

namespace ef {
namespace {
template<class F> bool each_token(std::string_view chord,F &&f) {
    while (!chord.empty()) {
        const auto end=chord.find_first_of(" \t");
        const auto name=chord.substr(0,end);
        if (!name.empty() && !f(name)) return false;
        if (end==chord.npos) break;
        chord.remove_prefix(end+1);
    }
    return true;
}
bool strip_inverse(std::string_view &name) {
    if (!name.starts_with("no_")) return false;
    name.remove_prefix(3);
    return true;
}
constexpr std::string_view noModifiers="no_modifiers";
}

uint16_t modifier_bit(int code) {
    switch (code) {
    case VK_SHIFT: return ModShift;
    case VK_CONTROL: return ModControl;
    case VK_MENU: return ModAlt;
    case VK_LSHIFT: return ModLeftShift;
    case VK_RSHIFT: return ModRightShift;
    case VK_LCONTROL: return ModLeftControl;
    case VK_RCONTROL: return ModRightControl;
    case VK_LMENU: return ModLeftAlt;
    case VK_RMENU: return ModRightAlt;
    case VK_LWIN: return ModLeftWin;
    case VK_RWIN: return ModRightWin;
    default: return 0;
    }
}

ParsedChord parse_chord(std::string_view text) {
    ParsedChord result;
    while (text.starts_with(' ') || text.starts_with('\t')) text.remove_prefix(1);
    while (text.ends_with(' ') || text.ends_with('\t')) text.remove_suffix(1);
    auto name=text;
    const bool inverse=strip_inverse(name);
    if (const int code=input_code(name)) {
        result.keys.push_back({code,inverse});
        return result;
    }
    each_token(text,[&](std::string_view token) {
        if (token==noModifiers) {
            for (int key:{VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN}) result.keys.push_back({key,true});
            return true;
        }
        auto name=token;
        const bool inverse=strip_inverse(name);
        const int code=input_code(name);
        if (code) result.keys.push_back({code,inverse});
        else result.unknown=token;
        return code!=0;
    });
    return result;
}

std::string canonical_chord(std::string_view text) {
    if (!parse_chord(text)) return {};
    while (text.starts_with(' ') || text.starts_with('\t')) text.remove_prefix(1);
    while (text.ends_with(' ') || text.ends_with('\t')) text.remove_suffix(1);
    std::string result;
    const auto add=[&](std::string_view token) {
        if (!result.empty()) result+=' ';
        auto name=token;
        if (strip_inverse(name)) result+="no_";
        const int code=token==noModifiers?0:input_code(name);
        auto preferred=code?key_name(code):std::string();
        // Both names of Ctrl and Alt are common. Keep the author's.
        const auto plain=name.starts_with("vk_")?name.substr(3):name;
        if (preferred.empty() || preferred==plain || modifier_bit(code)&ModAny) preferred=name;
        for (char c:preferred) if (c!=' ') result+=c;
        return true;
    };
    auto name=text;
    strip_inverse(name);
    if (input_code(name)) add(text);
    else each_token(text,add);
    return result;
}

void KeyFrame::request(int code) {
    if (asked[code]) return;
    asked[code]=true;
    requested.push_back(code);
}

bool KeyFrame::chord(std::string_view chord) {
    if (!focused) return false;
    auto entry=parsed.find(chord);
    if (entry==parsed.end()) {
        // Reloads may replace the bindings for as long as the game runs.
        if (parsed.size()>=4096) parsed.clear();
        auto result=parse_chord(chord);
        if (!result) result.keys.clear();
        entry=parsed.emplace(std::string(chord),std::move(result.keys)).first;
    }
    const auto &keys=entry->second;
    int trigger=0;
    for (const auto [code,inverse]:keys) {
        request(code);
        if (!inverse && !modifier_bit(code) && fresh[code] && (!trigger || order[code]>order[trigger])) trigger=code;
    }
    // A modifier released just before the frame still counts for a key it
    // was held with, and one pressed after that key does not.
    for (const auto [code,inverse]:keys) {
        const auto bit=trigger?modifier_bit(code):0;
        if ((bit?(mods[trigger]&bit)!=0:bool(down[code]))==inverse) return false;
    }
    return !keys.empty();
}

void FrameworkKeys::configure(const Scripts &scripts,bool hunting,std::ostream &log) {
    const auto &o=scripts.options();
    reload={input_code(o.reloadKey)};
    toggles={input_code(o.hudKey),input_code(o.modsKey),input_code(o.outlineKey),input_code(o.perfKey),input_code(o.phoneKey)};
    if (o.reloadKey!="f10") log<<"Reload shortcut key="<<o.reloadKey<<'\n';
    if (scripts.uses_single_key(o.reloadKey)) log<<"Reload shortcut shared with script key="<<o.reloadKey<<'\n';
    auto bind=[&](std::string_view key,const char *label,bool taken) -> Binding {
        if (!hunting || key.empty()) return {};
        const bool ctrl=key.starts_with("ctrl ");
        if (taken || (!ctrl && (key==o.reloadKey || scripts.uses_single_key(key) || key==o.hudKey ||
                                key==o.modsKey || key==o.outlineKey || key==o.perfKey || key==o.phoneKey))) {
            log<<label<<" shortcut conflict key="<<key<<'\n';
            return {};
        }
        log<<label<<" shortcut key="<<key<<'\n';
        return {input_code(ctrl?key.substr(5):key),ctrl};
    };
    capture=bind(o.captureKey,"Capture",false);
    skip=bind(o.skipKey,"Skip",capture.code && o.captureKey==o.skipKey);
}

void FrameworkKeys::watch(KeyFrame &frame) const {
    for (int code:{reload.code,capture.code,skip.code,toggles[0],toggles[1],toggles[2],toggles[3],toggles[4]})
        if (code) frame.request(code);
    if (toggles[0]) frame.request(VK_ESCAPE);
    for (int code:{VK_SHIFT,VK_CONTROL,VK_MENU}) frame.request(code);
}

bool FrameworkKeys::Binding::down(const KeyFrame &frame) {
    if (!code) return false;
    if (!frame.focused || frame.interrupted) blocked=true;
    if (!frame.focused) return false;
    if (!frame.down[code]) {blocked=false;return false;}
    if (blocked) return false;
    // Preserve F10 with any modifiers and the existing Ctrl chords. A
    // custom bare key must not fire when Ctrl is released before the key.
    if (code==VK_F10) return true;
    const auto mods=frame.fresh[code]?frame.mods[code]&ModAny:
        (frame.down[VK_CONTROL]?ModControl:0)|(frame.down[VK_MENU]?ModAlt:0)|(frame.down[VK_SHIFT]?ModShift:0);
    if (ctrl) return (mods&ModControl)!=0;
    if (mods) blocked=true;
    return !blocked;
}

bool KeyLatches::watch(KeyFrame &frame,uint64_t now) {
    bool changed=false;
    for (int code:frame.requested) {
        wanted[code]=now;
        if (watching[code]) continue;
        watching[code]=true;
        keys[code]={};
        codes.push_back(code);
        changed=true;
    }
    frame.requested.clear();
    frame.asked.reset();
    const auto stale=std::remove_if(codes.begin(),codes.end(),[&](int code) {
        if (now-wanted[code]<=Linger) return false;
        watching[code]=false;
        keys[code]={};
        return true;
    });
    if (stale!=codes.end()) changed=true;
    codes.erase(stale,codes.end());
    return changed;
}

void KeyLatches::consume(KeyFrame &frame) {
    frame.interrupted=interrupted;
    interrupted=false;
    frame.down.reset();
    frame.fresh.reset();
    for (int code:codes) {
        bool fresh=false;
        frame.down[code]=keys[code].consume(fresh);
        if (!fresh) continue;
        frame.fresh[code]=true;
        frame.mods[code]=keys[code].mods;
        frame.order[code]=keys[code].order;
    }
}

bool answers(std::string_view binding,std::string_view press) {
    const auto held=parse_chord(press),wanted=parse_chord(binding);
    if (!held || !wanted) return false;
    // A plain modifier may be held on either side. A named side is also the
    // plain one.
    constexpr int sides[][2]={{VK_LSHIFT,VK_SHIFT},{VK_RSHIFT,VK_SHIFT},{VK_LCONTROL,VK_CONTROL},
                              {VK_RCONTROL,VK_CONTROL},{VK_LMENU,VK_MENU},{VK_RMENU,VK_MENU}};
    const auto either=[&](int side,int plain) {
        return std::any_of(std::begin(sides),std::end(sides),[&](const auto &s) {return s[0]==side && s[1]==plain;});
    };
    bool used=false;
    for (const auto [code,inverse]:wanted.keys) {
        bool met=false;
        for (const auto &key:held.keys)
            met|=!key.inverse && (key.code==code || either(key.code,code) || (!inverse && either(code,key.code)));
        if (met==inverse) return false;
        used|=!inverse && code==held.keys.back().code;
    }
    return used;
}

bool presses_pad(std::string_view chord) {
    for (const auto [code,inverse]:parse_chord(chord).keys)
        if (!inverse && pad_family(code)) return true;
    return false;
}

void follow_pad_layout(std::vector<std::string> &chords) {
    using namespace input;
    constexpr int families[]={PlayStation,Xbox,Switch};
    const auto family_of=[](std::string_view name) {
        if (name.starts_with("no_")) name.remove_prefix(3);
        return pad_family(input_code(name));
    };
    bool named[3]{};
    for (const auto &chord:chords)
        each_token(chord,[&](std::string_view name) {
            for (int i=0;i<3;++i) if (family_of(name)==families[i]) named[i]=true;
            return true;
        });
    const auto source=std::find(std::begin(named),std::end(named),true);
    if (source==std::end(named)) return;
    const int from=families[source-std::begin(named)];
    const size_t written=chords.size();
    for (int i=0;i<3;++i) {
        if (named[i]) continue;
        for (size_t c=0;c<written;++c) {
            std::string copy;
            bool mapped=false,complete=true;
            each_token(chords[c],[&](std::string_view name) {
                if (!copy.empty()) copy+=' ';
                if (family_of(name)!=from) {copy+=name;return true;}
                const bool inverse=name.starts_with("no_");
                if (inverse) {copy+="no_";name.remove_prefix(3);}
                const int code=pad_code(families[i],pad_position(input_code(name)));
                if (!code) return complete=false;
                copy+=pad_name(code);
                mapped=true;
                return true;
            });
            if (mapped && complete && std::find(chords.begin(),chords.end(),copy)==chords.end()) chords.push_back(copy);
        }
    }
}

uint32_t pad_buttons(uint32_t buttons,uint32_t pov) {
    using namespace input;
    uint32_t bits=buttons&((1u<<DpadUp)-1);
    // Hundredths of a degree clockwise from up. Centred is 0xffff.
    if (pov<36000) {
        if (pov>=31500 || pov<=4500) bits|=1u<<DpadUp;
        if (pov>=4500 && pov<=13500) bits|=1u<<DpadRight;
        if (pov>=13500 && pov<=22500) bits|=1u<<DpadDown;
        if (pov>=22500 && pov<=31500) bits|=1u<<DpadLeft;
    }
    return bits;
}
}
