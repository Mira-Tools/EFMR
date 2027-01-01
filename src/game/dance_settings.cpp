#include "dance_settings.h"
#include "script/virtual_key.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <cstdio>
#include <iterator>
#include <tuple>
#include <vector>

namespace ef::dance {
namespace {
constexpr size_t maxBytes=8192;
std::string_view trim(std::string_view s) {
    const auto start=s.find_first_not_of(" \t\r");
    return start==s.npos?std::string_view{}:s.substr(start,s.find_last_not_of(" \t\r")-start+1);
}
bool number(std::string_view text,float low,float high,float &out) {
    float value{};
    const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),value);
    if (ec!=std::errc{} || end!=text.data()+text.size() || !(value>=low && value<=high)) return false;
    out=value;
    return true;
}
bool spot(std::string_view text,motion::Spot &out) {
    std::array<float,4> v{};
    for (size_t i=0;i<v.size();++i) {
        const auto comma=text.find(',');
        const float most=i==1?motion::spotHeight:i==3?360:motion::spotRange;
        if ((comma==text.npos)!=(i+1==v.size()) || !number(trim(text.substr(0,comma)),-most,most,v[i])) return false;
        text.remove_prefix(comma==text.npos?text.size():comma+1);
    }
    out=motion::within({v[0],v[1],v[2],v[3]});
    return true;
}
// place for the stage, place1 and so on for the dancers, or -1.
int place_index(std::string_view key) {
    constexpr std::string_view stem="place";
    if (!key.starts_with(stem) || key.size()>stem.size()+1) return -1;
    const int n=key.size()==stem.size()?0:key.back()-'0';
    return n>=0 && n<=int(motion::maxCast) && (n || key.size()==stem.size())?n:-1;
}
bool flag(std::string_view text,bool &out) {
    if (text!="on" && text!="off") return false;
    out=text=="on";
    return true;
}
}
Settings parse_settings(std::string_view text) {
    Settings invalid;
    invalid.valid=false;
    if (text.empty() || text.size()>maxBytes || text.find('\0')!=text.npos ||
        !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0)) return invalid;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    Settings s;
    s.present=true;
    bool section{};
    std::vector<std::string_view> seen;
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=trim(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (!section && line=="[motion]") {section=true;continue;}
        const auto eq=line.find('=');
        if (!section || eq==line.npos) return invalid;
        const auto key=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
        if (std::find(seen.begin(),seen.end(),key)!=seen.end()) return invalid;
        seen.push_back(key);
        bool ok=true;
        if (key=="enabled") ok=flag(value,s.enabled);
        else if (key=="folder") {
            // A single folder name, so nothing outside the runtime is read.
            ok=!value.empty() && value!="." && value!=".." && value.find_first_of("\\/:*?\"<>|")==value.npos;
            s.folder=value;
        }
        else if (key=="loop") ok=flag(value,s.loop);
        else if (key=="camera") ok=flag(value,s.camera);
        else if (key=="music") ok=flag(value,s.music);
        else if (key=="face") ok=flag(value,s.face);
        else if (key=="squad") ok=flag(value,s.squad);
        else if (key=="stop_on_move") ok=flag(value,s.stopOnMove);
        else if (key=="stop_in_fight") ok=flag(value,s.stopInFight);
        else if (key=="volume") ok=number(value,0,1,s.volume);
        else if (key=="fade") ok=number(value,0,5,s.fade);
        else if (key=="camera_distance") ok=number(value,.25f,4,s.cameraDistance);
        else if (key=="camera_height") ok=number(value,-2,2,s.cameraHeight);
        else if (key=="camera_fov") ok=number(value,-60,60,s.cameraFov);
        else if (key=="skirt") ok=flag(value,s.skirt);
        else if (key=="skirt_bones") {
            for (auto rest=value;value!="auto" && !rest.empty();) {
                const auto comma=rest.find(',');
                const auto name=trim(rest.substr(0,comma));
                if (motion::plain(name).empty()) return invalid;
                s.skirtBones.emplace_back(name);
                rest.remove_prefix(comma==rest.npos?rest.size():comma+1);
            }
            ok=!value.empty();
        }
        else if (key=="skirt_gravity") ok=number(value,0,1,s.skirtShape.gravity);
        else if (key=="skirt_follow") ok=number(value,0,2,s.skirtShape.follow);
        else if (key=="skirt_smoothing") ok=number(value,0,.95f,s.skirtShape.smoothing);
        else if (key=="skirt_radius") ok=number(value,0,2,s.skirtShape.radius);
        else if (key=="stand_ins") ok=flag(value,s.standIns);
        else if (key=="cast") {
            size_t who=1;
            for (auto rest=value;ok;) {
                const auto comma=rest.find(',');
                const auto name=trim(rest.substr(0,comma));
                ok=who<s.cast.size() && motion::character_name(name);
                if (ok) s.cast[who++]=name;
                if (comma==rest.npos) break;
                rest.remove_prefix(comma+1);
            }
        }
        else if (key=="place_ground") ok=flag(value,s.ground);
        else if (const int who=place_index(key);who>=0) ok=spot(value,s.places[size_t(who)]);
        else {
            const auto it=std::find(std::begin(keyNames),std::end(keyNames),key);
            if (it==std::end(keyNames)) return invalid;
            const auto i=size_t(it-std::begin(keyNames));
            if (value!="off") {
                s.keys[i]=layout_key(value);
                // Other shortcuts are compared by their preferred names.
                const auto preferred=key_name(s.keys[i]);
                s.names[i]=preferred.size()>1?preferred:std::string(value);
                ok=s.keys[i]!=0 && std::count(s.keys.begin(),s.keys.end(),s.keys[i])==1;
            }
        }
        if (!ok) return invalid;
    }
    return section?s:invalid;
}
std::string with_places(std::string_view text,const Places &places) {
    const std::string end=text.find("\r\n")!=text.npos || text.empty()?"\r\n":"\n";
    std::string out;
    std::array<bool,std::tuple_size_v<Places>> done{};
    const auto line=[&](size_t i) {
        const auto &p=places[i];
        done[i]=true;
        if (p==motion::Spot{}) return;
        std::array<char,96> buffer;
        const int n=snprintf(buffer.data(),buffer.size(),"%.3f,%.3f,%.3f,%.1f",p.x,p.y,p.z,p.turn);
        out+="place"+(i?std::to_string(i):std::string{})+"="+std::string(buffer.data(),size_t(n))+end;
    };
    bool section{};
    while (!text.empty()) {
        const auto stop=text.find('\n');
        const auto whole=text.substr(0,stop==text.npos?text.size():stop+1);
        text.remove_prefix(whole.size());
        const auto content=trim(whole.substr(0,whole.find('\n')));
        const auto eq=content.find('=');
        const int who=section && eq!=content.npos?place_index(trim(content.substr(0,eq))):-1;
        section|=content.ends_with("[motion]");
        if (who<0) out+=whole;
        else if (!done[size_t(who)]) line(size_t(who));
    }
    if (!out.empty() && out.back()!='\n') out+=end;
    if (!section) out+="[motion]"+end;
    for (size_t i=0;i<done.size();++i) if (!done[i]) line(i);
    return out;
}
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept {
    try {
        const auto path=base/"efmr-motion.ini";
        std::error_code error;
        if (!std::filesystem::exists(path,error)) return {};
        std::ifstream in(path,std::ios::binary);
        std::string text(maxBytes+1,'\0');
        in.read(text.data(),std::streamsize(text.size()));
        text.resize(size_t(in.gcount()));
        auto next=parse_settings(text);
        if (next.valid) return next;
    } catch (...) {}
    auto kept=previous;
    kept.valid=false;
    return kept;
}
}
