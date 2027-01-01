#include "voice_lines.h"
#include <algorithm>

namespace ef::voices {
void Lines::plan(Plan next) {
    std::lock_guard lock(guard);
    // The packages were read again, so what was wrong with them may be gone.
    if (next.table!=now.table) refused.clear();
    now=std::move(next);
    settle();
}
// Also without any choice there is something to do as long as the engine may
// have a line of the time before.
void Lines::settle() {
    const Reading usual{now.current};
    const bool something=!now.speakers.empty() || (now.table && !now.table->empty()) || std::any_of(events.begin(),events.end(),[&](const auto &e) {
        return !e.second.gone && (e.second.mixed || (e.second.loaded && *e.second.loaded!=usual));
    });
    // From here on nobody notes what the engine reads.
    if (!something) {
        events.clear();
        owners.clear();
        sources.clear();
    }
    busy.store(something,std::memory_order_release);
}
std::vector<uint32_t> Lines::outdated() const {
    std::lock_guard lock(guard);
    std::vector<uint32_t> out;
    for (const auto &[event,e]:events)
        if (!e.gone && (e.mixed || (e.loaded && *e.loaded!=wanted(event,e.speaker)))) out.push_back(event);
    return out;
}
void Lines::dropped(uint32_t event) {
    std::lock_guard lock(guard);
    events[event].gone=true;
    settle();
}
Reading Lines::wanted(uint32_t event,const std::string &speaker) const {
    Reading out{now.current};
    for (const auto &[name,language]:now.speakers) if (name==speaker) out.language=language;
    if (now.table)
        if (const auto it=now.table->events.find(event);it!=now.table->events.end() && !refused.contains(it->second.recording->id))
            out.custom=it->second.recording->id;
    return out;
}
bool Lines::before(uint32_t event,std::string_view speaker) {
    if (!active()) return false;
    std::lock_guard lock(guard);
    auto &e=events[event];
    e.speaker=speaker;
    const auto want=wanted(event,e.speaker);
    // What was read before this looked was read as the game does.
    return e.mixed || (e.loaded?*e.loaded!=want:want!=Reading{now.current});
}
float Lines::seconds(int32_t voice) const {
    if (!active()) return 0;
    std::lock_guard lock(guard);
    if (!now.table) return 0;
    const auto it=now.table->voices.find(voice);
    return it==now.table->voices.end() || refused.contains(it->second.recording->id)?0:it->second.recording->seconds;
}
std::optional<Reading> Lines::bank(uint32_t event) {
    if (!active()) return {};
    std::lock_guard lock(guard);
    const auto it=events.find(event);
    const bool supplied_=now.table && now.table->events.contains(event);
    if (it==events.end() && !supplied_) return {};
    return wanted(event,it==events.end()?std::string{}:it->second.speaker);
}
void Lines::opened(uint32_t event,Reading asked,bool other) {
    std::lock_guard lock(guard);
    auto &e=events[event];
    e.loaded=asked;
    e.mixed=e.gone=false;
    if (other) translated.fetch_add(1,std::memory_order_relaxed);
    if (asked.custom && now.table)
        if (const auto it=now.table->events.find(event);it!=now.table->events.end()) given[asked.custom]=it->second;
}
bool Lines::curious() const {
    std::lock_guard lock(guard);
    return !sources.empty() || !now.speakers.empty() || (now.table && !now.table->events.empty());
}
void Lines::sound(uint32_t event,Reading asked,int language,uint32_t object,uint32_t source) {
    std::lock_guard lock(guard);
    if (source) {
        // One number may stand for the recording in each language.
        if (language!=now.current) sources[source]=int8_t(language);
        else sources.erase(source);
    }
    auto &all=owners[object];
    bool listed=false;
    for (auto other:all) {
        if (other==event) {listed=true;continue;}
        // The engine has one sound for both, which now plays what this bank
        // says. The other line has to be read again before it is played.
        auto &e=events[other];
        if (e.loaded && !e.gone && *e.loaded!=asked) e.mixed=true;
    }
    if (!listed) all.push_back(event);
}
int Lines::language(uint32_t source) const {
    std::lock_guard lock(guard);
    const auto it=sources.find(source);
    return it==sources.end()?-1:it->second;
}
std::vector<int> Lines::languages() const {
    std::lock_guard lock(guard);
    std::vector<int> out;
    for (int i=0;i<LanguageCount;++i) if (now.open[size_t(i)] && i!=now.current) out.push_back(i);
    return out;
}
Supply Lines::recording(uint32_t id) const {
    if (!active()) return {};
    std::lock_guard lock(guard);
    const auto it=given.find(id);
    return it==given.end()?Supply{}:it->second;
}
Supply Lines::file(std::wstring_view name) const {
    std::lock_guard lock(guard);
    if (!now.table) return {};
    const auto out=now.table->file(name);
    return out && refused.contains(out.recording->id)?Supply{}:out;
}
void Lines::refuse(uint32_t id,std::string why) {
    std::lock_guard lock(guard);
    refused.emplace(id,std::move(why));
}
std::vector<std::string> Lines::refusals() const {
    std::lock_guard lock(guard);
    std::vector<std::string> out;
    for (const auto &[_,why]:refused) out.push_back(why);
    return out;
}
Lines::Counts Lines::counts() const {
    return {translated.load(std::memory_order_relaxed),supplied.load(std::memory_order_relaxed)};
}
}
