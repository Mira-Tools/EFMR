#include "cloth_settings.h"
#include "efmi/resources.h"
#include "motion/retarget.h"
#include "script/syntax.h"
#include <windows.h>
#include <algorithm>
#include <charconv>
#include <fstream>

namespace ef::cloth {
namespace {
constexpr size_t maxBytes=16384,maxGroups=32;
}
const Group *Settings::find(const std::vector<std::string> &roots) const {
    for (const auto &g:groups) {
        if (g.bones.empty()) return &g;
        for (const auto &root:roots) for (const auto &part:g.bones)
            if (root.find(part)!=std::string::npos) return &g;
    }
    return nullptr;
}
Settings parse_settings(std::string_view text) {
    Settings invalid;
    invalid.valid=false;
    if (text.empty() || text.size()>maxBytes || text.find('\0')!=text.npos ||
        !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0)) return invalid;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    Settings s;
    s.present=true;
    bool general{};
    Group *group{};
    std::vector<std::string> seen;
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=script::trim(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (line.front()=='[') {
            if (line.back()!=']') return invalid;
            const auto name=script::lower(script::trim(std::string_view(line).substr(1,line.size()-2)));
            const bool known=name=="cloth"?general:std::any_of(s.groups.begin(),s.groups.end(),[&](const Group &g) {return g.name==name;});
            if (name.empty() || known || s.groups.size()>=maxGroups) return invalid;
            seen.clear();
            group=nullptr;
            if (name=="cloth") general=true;
            else {
                s.groups.push_back({name});
                group=&s.groups.back();
            }
            continue;
        }
        const auto [key,value]=script::pair_of(line);
        if ((!general && !group) || value.empty() || std::find(seen.begin(),seen.end(),key)!=seen.end()) return invalid;
        seen.push_back(key);
        if (!group) {
            if (key=="enabled" && (value=="on" || value=="off")) s.enabled=value=="on";
            else if (key=="when" && (value=="always" || value=="motion")) s.motionOnly=value=="motion";
            else return invalid;
            continue;
        }
        if (key=="bones") {
            for (const auto &part:script::split(value)) {
                group->bones.push_back(motion::plain(part));
                if (group->bones.back().empty()) return invalid;
            }
            continue;
        }
        const auto it=std::find_if(ranges.begin(),ranges.end(),[&](const Range &r) {return r.name==key;});
        if (it==ranges.end()) return invalid;
        float number{};
        const auto [at,error]=std::from_chars(value.data(),value.data()+value.size(),number);
        if (error!=std::errc{} || at!=value.data()+value.size() || !(number>=0 && number<=it->most)) return invalid;
        group->values[size_t(it-ranges.begin())]=number;
    }
    return general || !s.groups.empty()?s:invalid;
}
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept {
    try {
        const auto path=base/"efmr-cloth.ini";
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
