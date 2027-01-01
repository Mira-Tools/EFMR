#include "voices.h"
#include "engine_link.h"
#include "voice_files.h"
#include "voice_settings.h"
#include "world_tick.h"
#include "efmi/resources.h"
#include "script/syntax.h"
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <thread>

namespace ef::voices {
namespace {
using namespace il2cpp;
using engine::Call;
// Ticks between looks for recordings that were not there. The player may
// download them in the meantime.
constexpr int retryTicks=1800;
// Lines of packages to ask the game about in one tick.
constexpr int matchesPerTick=48;
constexpr size_t maxHeard=256;
// VoiceType.Short: the line is an event of the sound engine.
constexpr int32_t shortLine=2;
constexpr uint32_t engineVersion=2023u<<16|1;
constexpr int UInt32=9;
// Beyond.Cfg.VoiceData: a position in the game's tables.
struct Voice {std::byte place[24];};

using Packages=std::vector<std::shared_ptr<const VoicePack>>;
// The packages of the folder after a read, the wanted ones first and in
// their order.
struct Shelf {
    Packages all;
    size_t wanted{};
};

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
    Call<int32_t(const void *)> kind;
    Call<uint32_t(Object)> event;    // the number of a name
    Call<uint32_t()> version;
    Call<int32_t(Object,uint32_t *)> load_package;
    Call<bool(Object,uint32_t,Object *)> remove;  // from the idle events
    Call<void(uint32_t)> unload;
    Object idle{};                   // static field
    size_t context[3]{SIZE_MAX,SIZE_MAX,SIZE_MAX}; // kind, speaker and name in a VoiceContext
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
    void (*play)(Object,const void *){};
    std::atomic<bool> wanted{};

    // Shared under guard.
    std::mutex guard;
    std::shared_ptr<const Settings> published=std::make_shared<Settings>();
    std::array<Pack,LanguageCount> shown{};
    int current=-1;
    std::shared_ptr<const Shelf> shelf=std::make_shared<Shelf>();
    unsigned reads{};                // of the folder
    std::vector<std::string> heard;
    std::vector<Table::Count> matched; // of the wanted packages
    std::string refused;             // why short lines stay as they are

    // Main thread only.
    std::shared_ptr<const Settings> active;
    Routes routes;
    std::array<Pack,LanguageCount> packs{};
    std::array<Weak,LanguageCount> records{};
    int spoken=-1,wait{};
    std::shared_ptr<const Shelf> used;
    std::optional<Matching> matching;
    std::shared_ptr<const Table> table;
    int tries{};                     // to step into the device
    engine::Notes notes;

    Lines lines;
    device::Device device{lines};
    device::Object *(*locate)(const void *,std::string &)=&device::locate;
    std::atomic<bool> follows{};     // short lines

    std::atomic<uint64_t> told{},lengths{},tracks{},failures{},elsewhere{},reread{};
    std::atomic<size_t> routed{};

    // Render thread only.
    Settings chosen;
    std::shared_ptr<const Shelf> listed;
    std::vector<Table::Count> counted;
    std::vector<std::string> complained;
    struct Snapshot {
        int state{},current=-1;
        bool enabled{};
        size_t routed{};
        uint64_t told{},failures{};
        std::array<Pack,LanguageCount> packs{};
        bool used[2]{};
        size_t packages{},supplied{};
        Lines::Counts lines{};
        uint64_t reread{};
        bool follows{},refused{};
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
// Steps in where the sound engine looks up files, once something needs it.
bool follow(Module &s) {
    if (s.device.attached()) return true;
    if (s.tries>=5) return false;
    ++s.tries;
    std::string why;
    if (!s.play || !s.load_package || !s.version) why="see missing";
    else if (const auto version=s.version();version!=engineVersion)
        why="another sound engine "+std::to_string(version>>16)+"."+std::to_string(version&0xffff);
    else if (auto *device=s.locate(reinterpret_cast<const void *>(s.load_package.fn),why)) {
        std::array<std::string,LanguageCount> names;
        for (int i=0;i<LanguageCount;++i) names[size_t(i)]=s.game.text(s.spelled(i));
        s.device.attach(device,names,s.spoken,why);
    }
    std::lock_guard lock(s.guard);
    s.refused=std::move(why);
    return s.device.attached();
}
// What the game knows about a line of a package.
Known ask(Module &s,const Recording &r) {
    alignas(16) Voice voice{};
    Known out;
    const auto name=s.game.api.string_new(r.voice.c_str());
    if (!s.find(name,&voice,&out.voice)) {
        // A short line may also go by the name of its event, which then has
        // to be there and to begin with the character.
        out.voice=0;
        if (!r.voice.starts_with(r.speaker+"_") || (!s.device.attached() && (s.tries || !follow(s)))) return out;
        out.event=s.event(name);
        if (s.device.contains(out.event)) out.kind=Known::Event;
        return out;
    }
    const auto path=s.source(&voice);
    out.path=s.game.text(path);
    const auto speaker=s.game.text(s.speaker(&voice));
    // The package has to mean the same character.
    if (out.path.empty() || (speaker!=r.speaker && !r.voice.starts_with(r.speaker+"_") && out.path.find("/"+r.speaker+"/")==out.path.npos)) return out;
    if (s.kind(&voice)==shortLine) {
        out.kind=Known::Event;
        out.event=s.event(path);
    } else out.kind=Known::File;
    return out;
}
// Returns whether the recordings to use are others than before.
bool match(Module &s) {
    std::shared_ptr<const Shelf> shelf;
    {
        std::lock_guard lock(s.guard);
        shelf=s.shelf;
    }
    if (shelf!=s.used) {
        s.used=shelf;
        s.matching.reset();
        if (shelf->wanted && s.find && s.kind && s.source && s.event)
            s.matching.emplace(Packages{shelf->all.begin(),shelf->all.begin()+ptrdiff_t(shelf->wanted)});
        else if (std::exchange(s.table,nullptr)) return true;
    }
    if (!s.matching) return false;
    for (int i=0;i<matchesPerTick;++i) {
        const auto *r=s.matching->next();
        if (!r) {
            s.table=s.matching->finish();
            s.matching.reset();
            std::lock_guard lock(s.guard);
            s.matched=s.table->counts;
            return true;
        }
        s.matching->answer(ask(s,*r));
    }
    return false;
}
// Drops a line that the game keeps for the next time, as the game does when
// it needs the room. One that is being played stays. The game then reads it
// again and waits until it is gone.
void drop(Module &s,uint32_t event) {
    const auto idle=s.game.read_static(s.idle);
    Object node{};
    if (!idle || !s.remove(idle,event,&node)) return;
    s.unload(event);
    s.lines.dropped(event);
    s.reread.fetch_add(1,std::memory_order_relaxed);
}
void plan(Module &s) {
    Plan p;
    p.current=int8_t(s.spoken);
    const bool on=s.active->active();
    if (on && s.active->shortLines)
        for (const auto &g:s.routes.given) if (g.second!=s.spoken) p.speakers.push_back(g);
    for (size_t i=0;i<p.open.size();++i) p.open[i]=s.packs[i]==Pack::Loaded;
    if (on) p.table=s.table;
    const bool needed=!p.speakers.empty() || (p.table && !p.table->empty());
    if (needed && !follow(s)) p={int8_t(s.spoken)};
    s.follows.store(on && s.active->shortLines && s.device.attached(),std::memory_order_relaxed);
    s.lines.plan(std::move(p));
    s.device.tidy();
    // Lines that share a recording would get that of the other version.
    for (const auto event:s.lines.outdated()) drop(s,event);
}
void look(Module &s) {
    std::shared_ptr<const Settings> next;
    {
        std::lock_guard lock(s.guard);
        next=s.published;
    }
    const int current=s.language();
    const bool fresh=next!=s.active,changed=fresh || current!=s.spoken;
    if (!changed && s.wait-->0) {
        if (match(s)) plan(s);
        return;
    }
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
    match(s);
    plan(s);
    // Whoever was told once has to follow the player's language from now on,
    // and a line that is in memory in another version has to go.
    if (!s.active->active() && s.routes.given.empty() && !s.lines.active()) s.wanted.store(false,std::memory_order_relaxed);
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

void hear(Module &s,const std::string &name) {
    // The names are nowhere to be seen in the game.
    s.notes.add("Voice speaker "+name);
    std::lock_guard lock(s.guard);
    if (s.heard.size()<maxHeard && std::find(s.heard.begin(),s.heard.end(),name)==s.heard.end()) s.heard.push_back(name);
}
// The language a recording is played in, or -1 for the one in use.
int language_of(Module &s,const void *voice) {
    const auto name=s.game.text(s.speaker(voice));
    if (name.empty()) return -1;
    hear(s,name);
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
        // A package tells the length of its recordings.
        if ((seconds=s.lines.seconds(id))>0 || language<0) return;
        if (s.kind && s.kind(voice)==shortLine && !s.follows.load(std::memory_order_relaxed)) return;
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

// The game's only way to a line, before the sound engine hears of it.
void play(Object context,const void *method) {
    auto &s=mod();
    guarded(s,[&] {
        if (!context) return;
        int32_t kind{};
        std::memcpy(&kind,static_cast<char *>(context)+s.context[0],sizeof kind);
        const auto speaker=s.game.text(engine::field(context,s.context[1]));
        if (!speaker.empty()) hear(s,speaker);
        const auto name=engine::field(context,s.context[2]);
        if (kind!=shortLine || !name || !s.lines.active()) return;
        const auto event=s.event(name);
        if (s.lines.before(event,speaker)) drop(s,event);
    });
    s.play(context,method);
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
        b.call(s.kind,data,"get_voType",ValueType,{});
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
    {
        // Without these short lines stay as they are, and packages are only
        // listed.
        const engine::Binder::Part part(b);
        const auto before=b.missing->size();
        const auto adapter=b.type("Beyond.Audio","AudioAdapter"),cache=b.type("Beyond.Audio","AudioAssetCache");
        const auto helper=b.type("Beyond.Audio","AudioAssetHelper"),player=b.type("Beyond.Gameplay.Audio","VoicePlayer");
        b.call(s.event,adapter,"ComputeIdFromString",UInt32,{{String}},true);
        b.call(s.version,b.type("","AkSoundEngine"),"GetMajorMinorVersion",UInt32,{},true);
        b.call(s.load_package,b.type("","AkSoundEnginePINVOKE"),"CSharp_LoadFilePackage",Int32,{{String},{UInt32}},true);
        b.call(s.unload,helper,"_UnloadPreparedEvent",Void,{{UInt32}},true);
        s.idle=b.statics(cache,"s_cachedEvents");
        // Another nested class.
        if (s.idle && classOf) b.call(s.remove,classOf(b.fields.field_get_type(s.idle)),"Remove",Boolean,{{UInt32},{GenericInst}});
        const auto line=b.type("Beyond.Gameplay.Audio","VoiceContext"),data=b.type("Beyond.Gameplay.Audio","RuntimeVoiceData");
        const auto inside=b.offset(line,"voiceData");
        constexpr const char *names[]={"voType","speakerChannel","data"};
        // Offsets in a struct count the header of a boxed one.
        for (size_t i=0;i<3;++i) if (const auto at=b.offset(data,names[i]);at!=SIZE_MAX && inside!=SIZE_MAX) s.context[i]=inside+at-2*sizeof(void *);
        Call<void()> play_;
        if (b.call(play_,player,"PlayVoice",Void,{{Class}},true) && b.missing->size()==before) hook(b,play_,"PlayVoice",&play,s.play);
    }
    Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    if (b.missing->empty() && !world::attach(reinterpret_cast<void *>(late.fn),world::Voices,&tick)) b.lack("TailLateTick hook");
    return b.missing->empty();
}

// Reads the packages on a thread of its own, those that did not change
// not again.
void stock(Module &s,const std::filesystem::path &base) {
    const auto folder=base/"Voices";
    std::error_code error;
    std::shared_ptr<const Shelf> before;
    unsigned number;
    {
        std::lock_guard lock(s.guard);
        number=++s.reads;
        if (!s.chosen.active() || !std::filesystem::is_directory(folder,error)) {
            if (!s.shelf->all.empty()) {
                s.shelf=std::make_shared<Shelf>();
                s.matched.clear();
            }
            if (!s.chosen.active() || s.chosen.packs.empty()) return;
        }
        before=s.shelf;
    }
    std::thread([&s,folder,before,number,packs=s.chosen.packs] {
        try {
            auto shelf=std::make_shared<Shelf>();
            const auto add=[&](const std::string &file,bool whole) {
                const auto path=pack_path(folder,file);
                for (const auto &p:before->all) {
                    std::error_code e;
                    if (p->path==path && p->recordings.empty()!=whole && p->same(path,e)) return shelf->all.push_back(p);
                }
                shelf->all.push_back(read_pack(path,whole));
            };
            std::vector<std::string> named;
            for (const auto &[file,on]:packs) {
                named.push_back(script::lower(file));
                if (on) add(file,true);
            }
            const auto good=std::stable_partition(shelf->all.begin(),shelf->all.end(),[](const auto &p) {return p->error.empty();});
            shelf->wanted=size_t(good-shelf->all.begin());
            for (const auto &[file,on]:packs) if (!on) add(file,false);
            for (const auto &file:pack_files(folder))
                if (std::find(named.begin(),named.end(),script::lower(file))==named.end()) add(file,false);
            // What is as unusable as before is no news.
            const auto alike=[](const auto &a,const auto &b) {return a==b || (a->path==b->path && !a->error.empty() && a->error==b->error);};
            std::lock_guard lock(s.guard);
            if (s.reads==number && (shelf->wanted!=s.shelf->wanted ||
                !std::equal(shelf->all.begin(),shelf->all.end(),s.shelf->all.begin(),s.shelf->all.end(),alike))) {
                s.shelf=std::move(shelf);
                s.matched.clear();
            }
        } catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
    }).detach();
}
const char *short_lines(const Module &s,size_t packages,bool refused) {
    if (!s.chosen.active() || !s.chosen.shortLines) return "off";
    if (s.follows.load()) return "following";
    return refused && (s.routed.load() || packages)?"unavailable":"idle";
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
    stock(s,base);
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
    std::shared_ptr<const Shelf> shelf;
    std::vector<Table::Count> matched;
    std::string refused;
    {
        std::lock_guard lock(s.guard);
        now.packs=s.shown;
        now.current=s.current;
        shelf=s.shelf;
        matched=s.matched;
        refused=s.refused;
    }
    if (shelf!=s.listed || matched!=s.counted) {
        for (size_t i=0;i<shelf->all.size();++i) {
            const auto &p=*shelf->all[i];
            log<<"Voice package \""<<p.file<<"\" ";
            if (!p.error.empty()) {log<<"unusable: "<<p.error<<'\n';continue;}
            log<<"id="<<p.id<<" version=\""<<p.version<<"\" entries="<<p.entries;
            if (i>=shelf->wanted) {log<<" off\n";continue;}
            log<<" readable="<<p.recordings.size();
            if (i<matched.size()) log<<" recognised="<<matched[i].recognised<<" used="<<matched[i].used;
            log<<'\n';
            if (shelf!=s.listed) for (const auto &why:p.problems) log<<"  "<<why<<'\n';
            if (shelf!=s.listed && p.skipped>p.problems.size()) log<<"  and "<<p.skipped-p.problems.size()<<" more\n";
        }
        s.listed=shelf;
        s.counted=matched;
    }
    for (auto &why:s.lines.refusals()) if (std::find(s.complained.begin(),s.complained.end(),why)==s.complained.end()) {
        log<<"Voice line left as it was: "<<why<<'\n';
        s.complained.push_back(std::move(why));
    }
    now.packages=shelf->wanted;
    for (const auto &c:matched) now.supplied+=c.used;
    now.lines=s.lines.counts();
    now.reread=s.reread.load();
    now.follows=s.follows.load();
    now.refused=!refused.empty();
    now.failures+=s.device.failures();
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
    log<<" shortLines="<<short_lines(s,now.packages,!refused.empty());
    if (!refused.empty()) log<<'('<<refused<<')';
    log<<" translated="<<now.lines.translated<<" reread="<<now.reread;
    if (now.packages) log<<" packages="<<now.packages<<" lines="<<now.supplied<<" supplied="<<now.lines.supplied;
    if (s.link.settled()) {
        if (!s.link.missing.empty()) log<<" missing="<<s.link.missing;
        if (!s.note.empty()) log<<" ("<<s.note<<')';
    }
    log<<std::endl;
}
Status status() {
    Status out;
    auto *m=made.load();
    if (!m) return out;
    auto &s=*m;
    constexpr const char *states[]={"waiting","waiting","starting","unavailable","active"};
    if (s.chosen.active()) out.state=states[s.link.state.load()];
    if (s.link.settled()) out.missing=s.link.missing+(s.link.missing.empty() || s.note.empty()?"":",")+s.note;
    std::shared_ptr<const Shelf> shelf;
    std::vector<Table::Count> matched;
    std::string refused;
    {
        std::lock_guard lock(s.guard);
        if (s.current>=0 && s.current<LanguageCount) out.language=languageNames[size_t(s.current)];
        for (size_t i=0;i<s.shown.size();++i)
            if (s.shown[i]!=Pack::Unknown) out.languages.emplace_back(languageNames[i],pack_name(s.shown[i]));
        out.heard=s.heard;
        shelf=s.shelf;
        matched=s.matched;
        refused=s.refused;
    }
    if (!refused.empty() && refused!="see missing") out.missing+=(out.missing.empty()?"":",")+refused;
    out.shortLines=short_lines(s,shelf->wanted,!refused.empty());
    const auto refusals=s.lines.refusals();
    for (size_t i=0;i<shelf->all.size();++i) {
        const auto &p=*shelf->all[i];
        Status::Package q{p.file,p.name,p.version,p.author,p.error,p.entries};
        q.enabled=std::any_of(s.chosen.packs.begin(),s.chosen.packs.end(),[&](const auto &c) {
            return c.second && script::lower(c.first)==script::lower(p.file);
        });
        if (i<shelf->wanted && i<matched.size()) {
            q.recognised=matched[i].recognised;
            q.used=matched[i].used;
        }
        q.problems=p.problems;
        for (const auto &why:refusals) if (why.starts_with(p.file+" ") && q.problems.size()<2*maxProblems) q.problems.push_back(why.substr(p.file.size()+1));
        out.packages.push_back(std::move(q));
    }
    const auto counts=s.lines.counts();
    out.translated=counts.translated;
    out.supplied=counts.supplied;
    out.failures=s.failures.load()+s.device.failures();
    return out;
}
}
