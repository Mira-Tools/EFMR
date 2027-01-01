#include "dash_settings.h"
#include "efmi/resources.h"
#include "script/syntax.h"
#include <algorithm>
#include <fstream>

namespace ef::dash {
namespace {
constexpr size_t maxBytes=16384,maxCharacters=256,maxName=64;
bool plain_name(std::string_view name) {
    return !name.empty() && name.size()<=maxName && std::all_of(name.begin(),name.end(),[](char c) {
        return (c>='a' && c<='z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='.';
    });
}
}
std::optional<bool> Settings::says(std::string_view character) const {
    const auto it=std::find_if(characters.begin(),characters.end(),[&](const auto &c) {return c.first==character;});
    return it==characters.end()?std::nullopt:std::optional(it->second);
}
Settings parse_settings(std::string_view text) {
    Settings invalid;
    invalid.valid=false;
    if (text.size()>maxBytes || text.find('\0')!=text.npos) return invalid;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    Settings s;
    s.present=true;
    bool section{},switched{};
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=script::trimmed(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (line.front()=='[') {
            if (section || script::lower(std::string(line))!="[dash]") return invalid;
            section=true;
            continue;
        }
        const auto split=line.find('=');
        if (!section || split==line.npos) return invalid;
        const auto name=script::lower(script::trim(line.substr(0,split))),value=script::lower(script::trim(line.substr(split+1)));
        if (value!="on" && value!="off") return invalid;
        const bool on=value=="on";
        if (name=="enabled") {
            if (switched) return invalid;
            switched=true;
            s.enabled=on;
            continue;
        }
        if (!plain_name(name) || s.characters.size()>=maxCharacters || s.says(name)) return invalid;
        s.characters.emplace_back(name,on);
    }
    return section?s:invalid;
}
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept {
    try {
        const auto path=base/"efmr-dash.ini";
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
std::string character_of(std::string_view prefab) {
    std::string name;
    for (const char c:prefab) name+=c>='A' && c<='Z'?char(c+32):c;
    // chr, its number and its name. An outfit or the kind of model follows.
    const auto number=name.find('_');
    if (!name.starts_with("chr_") || number==name.npos) return name;
    const auto who=name.find('_',number+1);
    if (who==name.npos) return name;
    const auto end=name.find_first_of("_(",who+1);
    return end==name.npos?name:name.substr(0,end);
}
}
