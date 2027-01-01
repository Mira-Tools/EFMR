#include "voice_settings.h"
#include "efmi/resources.h"
#include "script/syntax.h"
#include <algorithm>
#include <fstream>

namespace ef::voices {
namespace {
constexpr size_t maxBytes=16384,maxSpeakers=256,maxName=64;
constexpr std::pair<std::string_view,Language> spellings[]={
    {"cn",Chinese},{"zh",Chinese},{"en",English},{"jp",Japanese},{"ja",Japanese},{"kr",Korean},{"ko",Korean}};
int language(const std::string &name) {
    for (size_t i=0;i<languageNames.size();++i) if (name==languageNames[i]) return int(i);
    for (const auto &[word,value]:spellings) if (name==word) return value;
    return -1;
}
bool speaker(std::string_view name) {
    return !name.empty() && name.size()<=maxName && std::all_of(name.begin(),name.end(),[](char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='.';
    });
}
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
            if (section || script::lower(std::string(line))!="[voices]") return invalid;
            section=true;
            continue;
        }
        const auto split=line.find('=');
        if (!section || split==line.npos) return invalid;
        // Names of speakers keep their case. The game compares them as they are.
        const auto name=script::trimmed(line.substr(0,split));
        const auto value=script::lower(script::trim(line.substr(split+1)));
        if (script::lower(std::string(name))=="enabled") {
            if (switched || (value!="on" && value!="off")) return invalid;
            switched=true;
            s.enabled=value=="on";
            continue;
        }
        const int chosen=language(value);
        if (!speaker(name) || chosen<0 || s.speakers.size()>=maxSpeakers ||
            std::any_of(s.speakers.begin(),s.speakers.end(),[&](const Choice &c) {return c.first==name;})) return invalid;
        s.speakers.emplace_back(name,Language(chosen));
    }
    return section?s:invalid;
}
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept {
    try {
        const auto path=base/"efmr-voices.ini";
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
std::string_view pack_name(Pack pack) {
    constexpr std::string_view names[]={"not checked","not downloaded","failed","loaded"};
    return names[size_t(pack)];
}

std::array<bool,LanguageCount> Routes::needed(const Settings &settings,int current) {
    std::array<bool,LanguageCount> out{};
    if (settings.active()) for (const auto &[_,chosen]:settings.speakers) if (chosen!=current) out[size_t(chosen)]=true;
    return out;
}
std::vector<Choice> Routes::update(const Settings &settings,int current,const std::array<Pack,LanguageCount> &packs) {
    std::vector<Choice> out;
    if (current<0 || current>=LanguageCount) return out;
    const auto tell=[&](const std::string &speaker,Language chosen) {
        const auto it=std::find_if(given.begin(),given.end(),[&](const Choice &c) {return c.first==speaker;});
        if (it==given.end()) {
            // Nobody has to be told to speak as everybody does.
            if (chosen==current) return;
            given.emplace_back(speaker,chosen);
        } else if (it->second==chosen) return;
        else it->second=chosen;
        out.emplace_back(speaker,chosen);
    };
    std::vector<std::string> before;
    for (const auto &g:given) before.push_back(g.first);
    if (settings.active()) for (const auto &[speaker,chosen]:settings.speakers) {
        std::erase(before,speaker);
        const bool there=chosen==current || packs[size_t(chosen)]==Pack::Loaded;
        tell(speaker,there?chosen:Language(current));
    }
    for (const auto &speaker:before) tell(speaker,Language(current));
    return out;
}
int Routes::of(std::string_view speaker,int current) const {
    for (const auto &g:given) if (g.first==speaker) return g.second==current?-1:g.second;
    return -1;
}
}
