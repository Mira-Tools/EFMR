#include "login_settings.h"
#include "efmi/resources.h"
#include "script/syntax.h"
#include <algorithm>
#include <fstream>

namespace ef::login {
namespace {
constexpr size_t maxBytes=4096,maxName=128;
bool name(std::string_view s) {
    return s.size()<=maxName && std::all_of(s.begin(),s.end(),[](char c) {return c>' ' && c<0x7f && c!='/' && c!='\\';});
}
}
Settings parse_settings(std::string_view text) {
    Settings invalid;
    invalid.valid=false;
    if (text.size()>maxBytes || text.find('\0')!=text.npos) return invalid;
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    Settings s;
    s.present=true;
    bool section{},seen[3]{};
    while (!text.empty()) {
        const auto end=text.find('\n');
        const auto line=script::trimmed(text.substr(0,end));
        text.remove_prefix(end==text.npos?text.size():end+1);
        if (line.empty() || line.front()==';' || line.front()=='#') continue;
        if (line.front()=='[') {
            if (section || script::lower(std::string(line))!="[login]") return invalid;
            section=true;
            continue;
        }
        const auto split=line.find('=');
        if (!section || split==line.npos) return invalid;
        const auto key=script::lower(std::string(script::trimmed(line.substr(0,split))));
        // A note may follow the value.
        const auto rest=line.substr(split+1);
        const auto value=script::trimmed(rest.substr(0,rest.find(';')));
        const int which=key=="enabled"?0:key=="character"?1:key=="motion"?2:-1;
        if (which<0 || seen[which]) return invalid;
        seen[which]=true;
        if (which==0) {
            const auto on=script::lower(std::string(value));
            if (on!="on" && on!="off") return invalid;
            s.enabled=on=="on";
        } else if (!name(value)) return invalid;
        else (which==1?s.character:s.motion)=value;
    }
    return section?s:invalid;
}
Settings read_settings(const std::filesystem::path &base,const Settings &previous) noexcept {
    try {
        const auto path=base/"efmr-login.ini";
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
