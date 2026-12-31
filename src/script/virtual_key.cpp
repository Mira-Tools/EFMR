#include "virtual_key.h"
#include "vulkan/slot.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <windows.h>

namespace ef {
namespace {
// Every name a script may give a key, the preferred one first. Punctuation
// stands for its place on a US keyboard on every layout. The bare signs
// - + * are the numpad keys, as in the DX11 loader.
constexpr struct {int code;std::string_view names;} keyNames[]={
    {VK_LBUTTON,"lbutton"},{VK_RBUTTON,"rbutton"},{VK_CANCEL,"cancel"},{VK_MBUTTON,"mbutton"},
    {VK_XBUTTON1,"xbutton1"},{VK_XBUTTON2,"xbutton2"},{VK_BACK,"back backspace back_space"},{VK_TAB,"tab"},
    {VK_CLEAR,"clear"},{VK_RETURN,"return enter"},{VK_SHIFT,"shift"},{VK_CONTROL,"control ctrl"},
    {VK_MENU,"alt menu"},{VK_PAUSE,"pause"},{VK_CAPITAL,"capital caps capslock caps_lock"},
    {VK_KANA,"kana hangul hanguel"},{VK_JUNJA,"junja"},{VK_FINAL,"final"},{VK_KANJI,"kanji hanja"},
    {VK_ESCAPE,"escape"},{VK_CONVERT,"convert"},{VK_NONCONVERT,"nonconvert"},{VK_ACCEPT,"accept"},
    {VK_MODECHANGE,"modechange"},{VK_SPACE,"space"},{VK_PRIOR,"prior pgup pageup page_up"},
    {VK_NEXT,"next pgdn pagedown page_down"},{VK_END,"end"},{VK_HOME,"home"},{VK_LEFT,"left"},{VK_UP,"up"},
    {VK_RIGHT,"right"},{VK_DOWN,"down"},{VK_SELECT,"select"},{VK_PRINT,"print"},{VK_EXECUTE,"execute"},
    {VK_SNAPSHOT,"snapshot prscr printscreen print_screen"},{VK_INSERT,"insert"},{VK_DELETE,"delete"},
    {VK_HELP,"help"},{VK_LWIN,"lwin left_win left_windows"},{VK_RWIN,"rwin right_win right_windows"},
    {VK_APPS,"apps"},{VK_SLEEP,"sleep"},{VK_MULTIPLY,"multiply *"},{VK_ADD,"add +"},{VK_SEPARATOR,"separator"},
    {VK_SUBTRACT,"subtract -"},{VK_DECIMAL,"decimal"},{VK_DIVIDE,"divide"},{VK_NUMLOCK,"numlock"},
    {VK_SCROLL,"scroll"},{VK_LSHIFT,"lshift left_shift"},{VK_RSHIFT,"rshift right_shift"},
    {VK_LCONTROL,"lcontrol left_control lctrl left_ctrl"},{VK_RCONTROL,"rcontrol right_control rctrl right_ctrl"},
    {VK_LMENU,"lmenu left_menu lalt left_alt"},{VK_RMENU,"rmenu right_menu ralt right_alt"},
    {VK_BROWSER_BACK,"browser_back"},{VK_BROWSER_FORWARD,"browser_forward"},{VK_BROWSER_REFRESH,"browser_refresh"},
    {VK_BROWSER_STOP,"browser_stop"},{VK_BROWSER_SEARCH,"browser_search"},{VK_BROWSER_FAVORITES,"browser_favorites"},
    {VK_BROWSER_HOME,"browser_home"},{VK_VOLUME_MUTE,"volume_mute"},{VK_VOLUME_DOWN,"volume_down"},
    {VK_VOLUME_UP,"volume_up"},{VK_MEDIA_NEXT_TRACK,"media_next_track"},{VK_MEDIA_PREV_TRACK,"media_prev_track"},
    {VK_MEDIA_STOP,"media_stop"},{VK_MEDIA_PLAY_PAUSE,"media_play_pause"},{VK_LAUNCH_MAIL,"launch_mail"},
    {VK_LAUNCH_MEDIA_SELECT,"launch_media_select"},{VK_LAUNCH_APP1,"launch_app1"},{VK_LAUNCH_APP2,"launch_app2"},
    {VK_OEM_1,"; : oem_1 colon semicolon semi_colon"},{VK_OEM_PLUS,"= oem_plus plus equals"},
    {VK_OEM_COMMA,", < oem_comma comma"},{VK_OEM_MINUS,"oem_minus _ minus underscore"},
    {VK_OEM_PERIOD,". > oem_period period"},{VK_OEM_2,"/ ? oem_2 slash forward_slash question question_mark"},
    {VK_OEM_3,"` ~ oem_3 tilde grave"},{VK_OEM_4,"[ { oem_4"},
    {VK_OEM_5,"\\ | oem_5 backslash back_slash pipe vertical_bar"},{VK_OEM_6,"] } oem_6"},
    {VK_OEM_7,"' \" oem_7 quote double_quote"},{VK_OEM_8,"oem_8"},{VK_OEM_102,"oem_102"},
    {VK_PROCESSKEY,"processkey"},{VK_ATTN,"attn"},{VK_CRSEL,"crsel"},{VK_EXSEL,"exsel"},{VK_EREOF,"ereof"},
    {VK_PLAY,"play"},{VK_ZOOM,"zoom"},{VK_NONAME,"noname"},{VK_PA1,"pa1"},{VK_OEM_CLEAR,"oem_clear"}
};
}

int layout_key(std::string_view s) {
    if (s.starts_with("vk_")) s.remove_prefix(3);
    if (s.size()!=1 || s[0]=='/' || (s[0]>='a' && s[0]<='z') || (s[0]>='0' && s[0]<='9')) return virtual_key(s);
    const int code=VkKeyScanA(s[0])&255;
    return code==255?0:code;
}

int virtual_key(std::string_view s) {
    if (s.size()==1) {
        if (s[0]>='a' && s[0]<='z') return int(s[0]-'a'+'A');
        if (s[0]>='0' && s[0]<='9') return s[0];
    }
    if (s.starts_with("0x")) {
        int code=0;
        const auto end=s.data()+s.size();
        const auto [at,error]=std::from_chars(s.data()+2,end,code,16);
        return error==std::errc{} && at==end && code>0 && code<255?code:0;
    }
    if (s.starts_with("vk_")) {
        s.remove_prefix(3);
        // The prefix also works on letters and digits here.
        if (s.size()==1 && s[0]>='a' && s[0]<='z') return int(s[0]-'a'+'A');
        if (s.size()==1 && s[0]>='0' && s[0]<='9') return s[0];
    }
    using vk::slot_of;
    const int f=slot_of(s,"f");
    if (f>=1 && f<=24) return VK_F1+f-1;
    int num=slot_of(s,"numpad");
    if (num>=0 && num<=9) return VK_NUMPAD0+num;
    // Spelled with a space by old scripts.
    num=slot_of(s,"num ");
    if (num>=1 && num<=9) return VK_NUMPAD0+num;
    if (s=="num /") return VK_DIVIDE;
    if (s=="prnt scrn") return VK_SNAPSHOT;
    static const auto names=[] {
        std::unordered_map<std::string_view,int> all;
        for (auto [code,list]:keyNames)
            while (!list.empty()) {
                const auto end=std::min(list.find(' '),list.size());
                all.emplace(list.substr(0,end),code);
                list.remove_prefix(std::min(end+1,list.size()));
            }
        return all;
    }();
    const auto it=names.find(s);
    return it==names.end()?0:it->second;
}

using namespace input;
namespace {
// PlayStation and Switch indices follow the DirectInput button order of
// the DualShock 4, DualSense and Switch Pro Controller.
const std::map<std::string_view,int> &extra_names() {
    static const std::map<std::string_view,int> names={
        {"wheel_up",WheelUp},{"wheel_down",WheelDown},{"wheel_left",WheelLeft},{"wheel_right",WheelRight},
        {"numpad_enter",NumpadEnter},
        {"xb_dpad_up",Xbox+0},{"xb_dpad_down",Xbox+1},{"xb_dpad_left",Xbox+2},{"xb_dpad_right",Xbox+3},
        {"xb_start",Xbox+4},{"xb_back",Xbox+5},{"xb_left_thumb",Xbox+6},{"xb_right_thumb",Xbox+7},
        {"xb_left_shoulder",Xbox+8},{"xb_right_shoulder",Xbox+9},{"xb_guide",Xbox+10},
        {"xb_a",Xbox+12},{"xb_b",Xbox+13},{"xb_x",Xbox+14},{"xb_y",Xbox+15},
        {"xb_left_trigger",Xbox+XboxLeftTrigger},{"xb_right_trigger",Xbox+XboxRightTrigger},
        {"ps_square",PlayStation+0},{"ps_cross",PlayStation+1},{"ps_circle",PlayStation+2},
        {"ps_triangle",PlayStation+3},{"ps_l1",PlayStation+4},{"ps_r1",PlayStation+5},
        {"ps_l2",PlayStation+6},{"ps_r2",PlayStation+7},{"ps_share",PlayStation+8},{"ps_create",PlayStation+8},
        {"ps_options",PlayStation+9},{"ps_l3",PlayStation+10},{"ps_r3",PlayStation+11},
        {"ps_ps",PlayStation+12},{"ps_touchpad",PlayStation+13},{"ps_mute",PlayStation+14},
        {"ps_dpad_up",PlayStation+DpadUp},{"ps_dpad_down",PlayStation+DpadDown},
        {"ps_dpad_left",PlayStation+DpadLeft},{"ps_dpad_right",PlayStation+DpadRight},
        {"ns_b",Switch+0},{"ns_a",Switch+1},{"ns_y",Switch+2},{"ns_x",Switch+3},
        {"ns_l",Switch+4},{"ns_r",Switch+5},{"ns_zl",Switch+6},{"ns_zr",Switch+7},
        {"ns_minus",Switch+8},{"ns_plus",Switch+9},{"ns_left_stick",Switch+10},{"ns_right_stick",Switch+11},
        {"ns_home",Switch+12},{"ns_capture",Switch+13},
        {"ns_dpad_up",Switch+DpadUp},{"ns_dpad_down",Switch+DpadDown},
        {"ns_dpad_left",Switch+DpadLeft},{"ns_dpad_right",Switch+DpadRight}
    };
    return names;
}
// PlayStation positions by physical place: face buttons by bottom, right,
// left and top rather than by letter.
constexpr int none=-1;
constexpr int xboxPositions[]={DpadUp,DpadDown,DpadLeft,DpadRight,9,8,10,11,4,5,12,none,1,2,0,3,6,7};
constexpr int switchPositions[]={1,2,0,3,4,5,6,7,8,9,10,11,12,none};
}

namespace {
// Distinct trigger thresholds become codes of their own, so that a latch
// and a chord treat them as any other button. Entries never change.
struct TriggerCodes {
    std::array<TriggerLimit,Analogs> limits{};
    std::atomic<int> count{};
    std::mutex adding;
    int code(TriggerLimit limit) {
        const auto find=[&](int n) {
            for (int i=0;i<n;++i) if (limits[i]==limit) return Analog+i;
            return 0;
        };
        if (const int known=find(count.load(std::memory_order_acquire))) return known;
        std::lock_guard lock(adding);
        const int n=count.load(std::memory_order_relaxed);
        if (const int known=find(n)) return known;
        if (n==Analogs) return 0;
        limits[n]=limit;
        count.store(n+1,std::memory_order_release);
        return Analog+n;
    }
};
TriggerCodes &trigger_codes() {static TriggerCodes codes;return codes;}

// xb_a reads any controller and xb1_a to xb4_a a single one. A trigger may
// add "> n" with n from 0 to 255.
int xbox_code(std::string_view s) {
    if (s.size()<4 || !s.starts_with("xb")) return 0;
    const int pad=s[2]>='1' && s[2]<='4'?s[2]-'1':-1;
    if (s[pad<0?2:3]!='_') return 0;
    const auto more=s.find('>');
    auto name=s.substr(0,more);
    while (name.ends_with(' ')) name.remove_suffix(1);
    const auto &names=extra_names();
    const auto it=pad<0?names.find(name):names.find("xb"+std::string(name.substr(3)));
    if (it==names.end()) return 0;
    const int button=it->second-Xbox;
    if (more==s.npos) return pad<0?it->second:XboxPads+pad*32+button;
    if (button<XboxLeftTrigger) return 0;
    auto limit=s.substr(more+1);
    while (limit.starts_with(' ')) limit.remove_prefix(1);
    int above=0;
    const auto end=limit.data()+limit.size();
    const auto [at,error]=std::from_chars(limit.data(),end,above);
    if (error!=std::errc{} || at!=end || above<0) return 0;
    return trigger_codes().code({int8_t(pad),button==XboxRightTrigger,uint8_t(std::min(above,254))});
}
}

int input_code(std::string_view s) {
    if (const int key=virtual_key(s)) return key;
    if (s.starts_with("xb")) return xbox_code(s);
    const auto &names=extra_names();
    auto it=names.find(s);
    return it==names.end()?0:it->second;
}

TriggerLimit trigger_limit(int code) {
    const auto &codes=trigger_codes();
    const int i=code-Analog;
    return i>=0 && i<codes.count.load(std::memory_order_acquire)?codes.limits[i]:TriggerLimit{};
}

std::string key_name(int code) {
    if ((code>='A' && code<='Z')) return {char(code-'A'+'a')};
    if (code>='0' && code<='9') return {char(code)};
    if (code>=VK_F1 && code<=VK_F24) return "f"+std::to_string(code-VK_F1+1);
    if (code>=VK_NUMPAD0 && code<=VK_NUMPAD9) return "numpad"+std::to_string(code-VK_NUMPAD0);
    for (const auto &[key,names]:keyNames) if (key==code) return std::string(names.substr(0,names.find(' ')));
    for (const auto &[name,value]:extra_names()) if (value==code) return std::string(name);
    return {};
}

int pad_family(int code) {
    if ((code>=Xbox && code<PlayStation) || code>=XboxPads) return Xbox;
    if (code>=PlayStation && code<Switch) return PlayStation;
    if (code>=Switch) return Switch;
    return 0;
}

int pad_position(int code) {
    // A numbered controller or a trigger threshold has no counterpart.
    if (code>=XboxPads) return none;
    const int family=pad_family(code);
    const int i=code-family;
    if (family==PlayStation) return i;
    if (family==Xbox) return i<int(std::size(xboxPositions))?xboxPositions[i]:none;
    if (family==Switch) return i>=DpadUp?i:i<int(std::size(switchPositions))?switchPositions[i]:none;
    return none;
}

int pad_code(int family,int position) {
    if (position<0 || !family) return 0;
    for (int i=0;i<PlayStation-Xbox;++i)
        if (pad_position(family+i)==position && !pad_name(family+i).empty()) return family+i;
    return 0;
}

std::string_view pad_name(int code) {
    if (!pad_family(code)) return {};
    for (const auto &[name,value]:extra_names()) if (value==code) return name;
    return {};
}
}
