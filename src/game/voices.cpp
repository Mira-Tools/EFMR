#include "voices.h"
#include "engine_link.h"
#include "voice_settings.h"
#include "world_tick.h"
#include <MinHook.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <ostream>

namespace ef::voices {
namespace {
using namespace il2cpp;
using engine::Call;
// Ticks between looks for recordings that were not there. The player may
// download them in the meantime.
constexpr int retryTicks=1800;
// Beyond.Cfg.VoiceData: a position in the game's tables.
struct Voice {std::byte place[24];};

struct Module {
    engine::Live game;
    engine::Link link;
    Call<int32_t()> language;
    Call<Object(int32_t)> spelled;
    Call<void(Object,int32_t)> choose;
    Call<uint8_t(Object)> blockOf;
    Call<bool(Object,uint8_t)> downloaded;
    Call<Object()> files;
    Call<Object(Object,uint8_t)> block;
    Call<bool(Object,void *)> load;
    Call<bool(Object,void *,int32_t *)> find;
    Call<Object(const void *)> speaker,source;
    Call<float(const void *,int32_t)> lengthIn;
    Call<Object(int32_t,Object,Object)> lipsIn;
    Object preferences{},mainPack{}; // static fields
    Object (*create)(Object){};
    Object record{};                 // the class that lists loaded files
    size_t loadedAt=SIZE_MAX;        // in a boxed one
    std::string note;
    // The originals behind the hooks.
    float (*lengthOf)(int32_t,void *,const void *){};
    Object (*lips)(Object,const void *){};
    Object (*lipsFor)(Object,Object,const void *){};
    std::atomic<bool> wanted{};

    // Shared under guard.
    std::mutex guard;
    std::shared_ptr<const Settings> published=std::make_shared<Settings>();
    std::array<Pack,LanguageCount> shown{};
    int current=-1;

    // Main thread only.
    std::shared_ptr<const Settings> active;
    Routes routes;
    std::array<Pack,LanguageCount> packs{};
    std::array<Weak,LanguageCount> records{};
    int spoken=-1,wait{};
    engine::Notes notes;

    std::atomic<uint64_t> told{},lengths{},tracks{},failures{},elsewhere{};
    std::atomic<size_t> routed{};

    // Render thread only.
    Settings chosen;
    struct Snapshot {
        int state{},current=-1;
        bool enabled{};
        size_t routed{};
        uint64_t told{},failures{};
        std::array<Pack,LanguageCount> packs{};
        bool used[2]{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
std::atomic<Module *> made{};

// Whether the game has opened its main recordings. It opens those of a
// language only after them, and so does this.
bool opened(const Module &s) {
    std::byte value[64]{};
    s.game.fields.field_static_get_value(s.mainPack,value);
    bool loaded{};
    std::memcpy(&loaded,value+s.loadedAt-2*sizeof(void *),sizeof loaded);
    return loaded;
}
// Opens the recordings of a second language beside the first. The game's
// own way closes those in use before it opens others, because it keeps one
// list for the language. The step behind it takes the list as an argument,
// so the files go into a list of this module and the game's stays complete.
Pack open(Module &s,int language) {
    const auto name=s.spelled(language);
    const auto kind=name?s.blockOf(name):uint8_t{};
    const auto preferences=s.game.read_static(s.preferences);
    // Both the recordings and the lips have to be there. Asking does not
    // start a download.
    if (!kind || !preferences || !s.downloaded(preferences,kind)) return Pack::Absent;
    const auto store=s.files();
    const auto found=store?s.block(store,kind):nullptr;
    if (!found) return Pack::Absent;
    auto &kept=s.records[size_t(language)];
    if (!kept) {
        const auto fresh=s.create(s.record);
        if (!fresh) return Pack::Failed;
        kept=s.game.keep(fresh,false);
    }
    const auto record=s.game.api.gchandle_get_target(kept);
    return s.load(found,static_cast<char *>(record)+2*sizeof(void *))?Pack::Loaded:Pack::Failed;
}
void look(Module &s) {
    std::shared_ptr<const Settings> next;
    {
        std::lock_guard lock(s.guard);
        next=s.published;
    }
    const int current=s.language();
    const bool fresh=next!=s.active,changed=fresh || current!=s.spoken;
    if (!changed && s.wait-->0) return;
    s.active=std::move(next);
    s.spoken=current;
    s.wait=retryTicks;
    const auto needed=Routes::needed(*s.active,current);
    for (int i=0;i<LanguageCount;++i) {
        auto &pack=s.packs[size_t(i)];
        // A failure may have opened a part. Only new settings try again.
        if (!needed[size_t(i)] || pack==Pack::Loaded || (pack==Pack::Failed && !fresh)) continue;
        // Nothing is open yet, as on the way in. Look again soon.
        if (!opened(s)) {s.wait=60;continue;}
        pack=open(s,i);
    }
    for (const auto &[speaker,language]:s.routes.update(*s.active,current,s.packs)) {
        s.choose(s.game.api.string_new(speaker.c_str()),language);
        s.told.fetch_add(1,std::memory_order_relaxed);
    }
    size_t routed=0;
    for (const auto &g:s.routes.given) routed+=g.second!=current;
    s.routed.store(routed,std::memory_order_relaxed);
    // Whoever was told once has to follow the player's language from now on.
    if (!s.active->active() && s.routes.given.empty()) s.wanted.store(false,std::memory_order_relaxed);
    std::lock_guard lock(s.guard);
    s.shown=s.packs;
    s.current=current;
}
void tick(void *,float) {
    auto &s=mod();
    if (!s.wanted.load(std::memory_order_relaxed) || !s.link.on_main()) return;
    // A managed exception must not unwind into the game's caller.
    try {look(s);}
    catch (...) {
        s.wait=retryTicks;
        s.failures.fetch_add(1,std::memory_order_relaxed);
    }
}

// The language a recording is played in, or -1 for the one in use.
int language_of(Module &s,const void *voice) {
    const auto name=s.game.text(s.speaker(voice));
    if (name.empty()) return -1;
    // The names are nowhere to be seen in the game.
    s.notes.add("Voice speaker "+name);
    return s.routes.of(name,s.spoken);
}
template<class F> void guarded(Module &s,F work) {
    if (!s.wanted.load(std::memory_order_relaxed)) return;
    if (!s.link.on_main()) {
        s.elsewhere.fetch_add(1,std::memory_order_relaxed);
        return;
    }
    try {work();} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}
// The game takes the length from the column of the language in use.
float length_of(int32_t id,void *voice,const void *method) {
    auto &s=mod();
    float seconds=0;
    guarded(s,[&] {
        const int language=language_of(s,voice);
        if (language<0) return;
        // Without a file of its own the sound engine picks the recording,
        // which stays in the language in use.
        const auto file=s.source(voice);
        if (!file || !s.game.api.string_length(file)) return;
        const Voice copy=*static_cast<const Voice *>(voice);
        seconds=s.lengthIn(&copy,language);
    });
    if (seconds>0) {
        s.lengths.fetch_add(1,std::memory_order_relaxed);
        return seconds;
    }
    return s.lengthOf(id,voice,method);
}
Object lips_in(Module &s,Object line,Object suffix) {
    Object path{};
    guarded(s,[&] {
        alignas(16) Voice voice{};
        int32_t id{};
        if (!line || !s.routed.load(std::memory_order_relaxed) || !s.find(line,&voice,&id)) return;
        const int language=language_of(s,&voice);
        if (language>=0) path=s.lipsIn(language,line,suffix?suffix:s.game.api.string_new(""));
    });
    if (path) s.tracks.fetch_add(1,std::memory_order_relaxed);
    return path;
}
Object lips(Object line,const void *method) {
    auto &s=mod();
    const auto path=lips_in(s,line,nullptr);
    return path?path:s.lips(line,method);
}
Object lips_for(Object line,Object suffix,const void *method) {
    auto &s=mod();
    const auto path=lips_in(s,line,suffix);
    return path?path:s.lipsFor(line,suffix,method);
}

template<class F> void hook(engine::Binder &b,const Call<void()> &method,const char *name,F detour,F &original) {
    if (original || !method) return;
    const auto target=reinterpret_cast<void *>(method.fn);
    void *next{};
    if (MH_CreateHook(target,reinterpret_cast<void *>(detour),&next)==MH_OK) {
        original=reinterpret_cast<F>(next);
        if (MH_EnableHook(target)==MH_OK) return;
        MH_RemoveHook(target);
        original=nullptr;
    }
    b.lack(std::string(name)+" hook");
}
bool discover(engine::Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    const auto voice=b.type("Beyond.Gameplay.Audio","VoiceI18n"),loader=b.type("Beyond.Audio","AudioVFSLoader");
    const auto store=b.type("Beyond.VFS","VirtualFileSystem"),preferences=b.type("Beyond.Gameplay","ResourcePreferencesManager");
    b.call(s.language,voice,"GetCurrentLanguage",ValueType,{},true);
    b.call(s.spelled,voice,"GetLanguageName",String,{{ValueType}},true);
    b.call(s.choose,voice,"SetSpeakerCustomLang",Void,{{String},{ValueType}},true);
    b.call(s.blockOf,loader,"_GetVfsBlockTypeFromLanguage",ValueType,{{String}},true);
    b.call(s.load,loader,"_TryLoadPcksFromVfsInfo",Boolean,{{Class},{ValueType}},true);
    b.call(s.downloaded,preferences,"IsVoiceResourceReady",Boolean,{{ValueType}});
    b.call(s.files,store,"get_instance",Class,{},true);
    b.call(s.block,store,"GetVFBlockByType",Class,{{ValueType}});
    s.preferences=b.statics(b.type("Beyond.Gameplay","GameInstance"),"resPrefManager");
    // The class is nested and has no name to look up. Its fields lead there.
    Object (*classOf)(Object){};
    s.mainPack=b.statics(loader,"s_loadedMainPckInfo");
    if (b.exported(s.create,"il2cpp_object_new") && b.exported(classOf,"il2cpp_class_from_type") && s.mainPack)
        s.record=classOf(b.fields.field_get_type(s.mainPack));
    if (!s.record) b.lack("VfsLoadedInfo");
    s.loadedAt=b.offset(s.record,"isLoaded");
    if (s.loadedAt!=SIZE_MAX && (s.loadedAt<2*sizeof(void *) || s.loadedAt>=2*sizeof(void *)+63)) b.lack("VfsLoadedInfo layout");
    {
        // Sound comes first. Without these the length or the lips stay
        // those of the language in use.
        const engine::Binder::Part part(b);
        const auto utils=b.type("Beyond.Gameplay.Audio","VoiceUtils"),mouth=b.type("Beyond.Gameplay.View.LipSync","LipSyncUtils");
        Call<void()> length,plain,suffixed;
        const auto data=b.type("Beyond.Cfg","VoiceData");
        if (b.call(s.speaker,data,"get_speakerChannel",String,{}) && b.call(s.source,data,"get_path",String,{})) {
            if (b.call(s.lengthIn,utils,"_GetConfiguredVoiceDuration",Float,{{ValueType},{ValueType}},true) &&
                b.call(length,utils,"_GetVoDurationFromVoData",Float,{{Int32},{ValueType}},true))
                hook(b,length,"_GetVoDurationFromVoData",&length_of,s.lengthOf);
            if (b.call(s.find,utils,"TryGetVoiceData",Boolean,{{String},{ValueType},{Int32}},true) &&
                b.call(s.lipsIn,mouth,"GetLipSyncTrackPath",String,{{ValueType},{String},{String}},true) &&
                b.call(plain,mouth,"GetLipSyncTrackPath",String,{{String}},true) &&
                b.call(suffixed,mouth,"GetLipSyncTrackPath",String,{{String},{String}},true)) {
                hook(b,plain,"GetLipSyncTrackPath",&lips,s.lips);
                hook(b,suffixed,"GetLipSyncTrackPath",&lips_for,s.lipsFor);
            }
        }
    }
    Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (b.missing->empty() && !world::attach(reinterpret_cast<void *>(late.fn),world::Voices,&tick)) b.lack("TailLateTick hook");
    return b.missing->empty();
}
}

void configure(const std::filesystem::path &base,std::ostream &log) {
    auto *m=made.load();
    auto next=read_settings(base,m?m->chosen:Settings{});
    if (!next.valid) log<<"Voice settings unrecognised, keeping previous selection\n";
    if (!m && !next.active()) return;
    auto &s=mod();
    made.store(&s);
    s.chosen=std::move(next);
    {
        std::lock_guard lock(s.guard);
        s.published=std::make_shared<Settings>(s.chosen);
    }
    s.wanted.store(true,std::memory_order_relaxed);
    // Once connected it stays, to tell everybody their own language again.
    if (s.chosen.active() || !s.link.ready()) s.link.request(s.chosen.active());
}
void on_frame() {
    if (auto *s=made.load()) s->link.on_frame(s->game.api,s->game.fields,&discover);
}
void report(std::ostream &log) {
    auto *m=made.load();
    if (!m) return;
    auto &s=*m;
    s.notes.write(log);
    Module::Snapshot now{s.link.state.load(),-1,s.chosen.active(),s.routed.load(),s.told.load(),s.failures.load()};
    {
        std::lock_guard lock(s.guard);
        now.packs=s.shown;
        now.current=s.current;
    }
    now.used[0]=s.lengths.load()!=0;
    now.used[1]=s.tracks.load()!=0;
    if (now==s.reported) return;
    s.reported=now;
    log<<"Voices "<<(now.enabled?engine::label(now.state):"off")<<" language="
       <<(now.current>=0 && now.current<LanguageCount?languageNames[size_t(now.current)]:"unknown")
       <<" speakers="<<s.chosen.speakers.size()<<" changed="<<now.routed;
    for (size_t i=0;i<now.packs.size();++i) if (now.packs[i]!=Pack::Unknown) log<<' '<<languageNames[i]<<"=\""<<pack_name(now.packs[i])<<'"';
    log<<" told="<<now.told<<" lengths="<<s.lengths.load()<<" lips="<<s.tracks.load()<<" failures="<<now.failures;
    // Calls that another thread of the game made keep the language in use.
    if (const auto n=s.elsewhere.load()) log<<" otherThreads="<<n;
    if (s.link.settled()) {
        if (!s.link.missing.empty()) log<<" missing="<<s.link.missing;
        if (!s.note.empty()) log<<" ("<<s.note<<')';
    }
    log<<std::endl;
}
}
