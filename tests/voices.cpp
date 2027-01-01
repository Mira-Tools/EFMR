#include "fake_engine.h"
#include "voice_fixture.h"
#include "game/voices.cpp"
#include <iostream>
#include <set>
#include <sstream>

using namespace ef;
using namespace ef::voices;
namespace fs=std::filesystem;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return 1;}} while(0)
namespace {
// A line in the game's tables.
struct Line {
    const char16_t *speaker,*path;
    int32_t kind,id;
    float seconds[LanguageCount];
};
std::map<std::u16string,Line> table{
    {u"chr_a_hit",{u"chr_a",u"chr_a_hit_event",2,11,{1,2,3,4}}},
    {u"chr_a_talk",{u"chr_a",u"v1/characters/chr_a/chr_a_talk.wem",0,12,{5,6,7,8}}},
    {u"chr_b_hit",{u"chr_b",u"chr_b_hit_event",2,13,{9,9,9,9}}}};
std::vector<std::unique_ptr<std::u16string>> strings;
Object text(std::u16string s) {
    strings.push_back(std::make_unique<std::u16string>(std::move(s)));
    return strings.back().get();
}
const Line &line(const void *voice) {
    const Line *l;
    std::memcpy(&l,voice,sizeof l);
    return *l;
}
int current;
bool downloaded=true,throwing;
std::vector<std::pair<std::u16string,int>> told;
std::vector<uint32_t> dropped;
std::vector<Object> played;
std::set<uint32_t> idle;
Object files[16],hook[16];
device::Name names[5];
device::Object engineFiles;
uint32_t number(const std::u16string &name) {
    uint32_t h=2166136261u;
    for (auto c:name) h=h*16777619u^uint8_t(c);
    return h;
}
// A VoiceContext: a header, then what the module reads.
struct Context {void *header[2]{};int32_t kind{};int32_t pad{};Object speaker{},name{};};

void connect_fake(Module &s) {
    fake::bind(s.game.api);
    s.game.api.string_new=[](const char *t)->Object {return text({t,t+std::strlen(t)});};
    s.game.keep=[](Object o,bool)->Weak {fake::handles()[100]=o;return 100;};
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
    static std::byte record[64]{};
    s.game.fields.field_static_get_value=[](Object slot,void *out) {
        if (slot==&table) {const bool loaded=true;std::memcpy(static_cast<std::byte *>(out)+16,&loaded,1);}
        else *static_cast<Object *>(out)=slot;
    };
    s.mainPack=&table;
    s.loadedAt=16+2*sizeof(void *);
    s.preferences=&strings;
    s.record=record;
    s.create=[](Object o)->Object {return o;};
    s.language.fn=[](const void *) {return int32_t(current);};
    s.spelled.fn=[](int32_t i,const void *)->Object {return text({languageNames[size_t(i)].begin(),languageNames[size_t(i)].end()});};
    s.choose.fn=[](Object name,int32_t l,const void *) {told.emplace_back(*static_cast<std::u16string *>(name),l);};
    s.blockOf.fn=[](Object,const void *) {return uint8_t(103);};
    s.downloaded.fn=[](Object,uint8_t,const void *) {return downloaded;};
    s.files.fn=[](const void *)->Object {return &files;};
    s.block.fn=[](Object,uint8_t,const void *)->Object {return &hook;};
    s.load.fn=[](Object,void *,const void *) {return true;};
    s.find.fn=[](Object name,void *voice,int32_t *id,const void *) {
        if (throwing) throw 1;
        const auto it=table.find(*static_cast<std::u16string *>(name));
        if (it==table.end()) return false;
        const Line *l=&it->second;
        std::memcpy(voice,&l,sizeof l);
        *id=l->id;
        return true;
    };
    s.speaker.fn=[](const void *v,const void *)->Object {return text(line(v).speaker);};
    s.source.fn=[](const void *v,const void *)->Object {return text(line(v).path);};
    s.kind.fn=[](const void *v,const void *) {return line(v).kind;};
    s.lengthIn.fn=[](const void *v,int32_t l,const void *) {return line(v).seconds[l];};
    s.lengthOf=[](int32_t,void *v,const void *) {return line(v).seconds[current];};
    s.event.fn=[](Object name,const void *) {return number(*static_cast<std::u16string *>(name));};
    s.version.fn=[](const void *) {return engineVersion;};
    s.load_package.fn=[](Object,uint32_t *,const void *) {return int32_t(1);};
    s.idle=&idle;
    s.remove.fn=[](Object cache,uint32_t e,Object *node,const void *) {*node=cache;return idle.erase(e)!=0;};
    s.unload.fn=[](uint32_t e,const void *) {dropped.push_back(e);};
    s.context[0]=offsetof(Context,kind);s.context[1]=offsetof(Context,speaker);s.context[2]=offsetof(Context,name);
    s.play=[](Object c,const void *) {played.push_back(c);};
    const wchar_t *folders[]={L"sfx",L"chinese",L"english",L"japanese",L"korean"};
    for (int i=0;i<5;++i) {wcscpy_s(names[i].text,folders[i]);names[i].id=uint16_t(i);}
    // The only event there is beside those of the table.
    InitializeCriticalSection(&engineFiles.lock);
    files[device::Find]=reinterpret_cast<void *>(+[](device::Object *,device::Open *q,device::File **out) {
        static device::File file;
        *out=&file;
        return int(q->number==number(u"chr_c_cry")?device::Success:device::NotFound);
    });
    hook[device::Close]=reinterpret_cast<void *>(+[](void *,device::File *) {return int(device::Success);});
    engineFiles.files=files;engineFiles.hook=hook;engineFiles.names=names;engineFiles.count=5;engineFiles.current=1;
    s.locate=[](const void *import,std::string &) {return import?&engineFiles:nullptr;};
}
void use(Module &s,const char *settings) {
    s.chosen=parse_settings(settings);
    s.published=std::make_shared<Settings>(s.chosen);
    s.wanted=true;
}
void speak(const char16_t *name) {
    const auto &l=table.at(name);
    Context c;
    c.kind=l.kind;
    c.speaker=text(l.speaker);
    c.name=text(l.path);
    play(&c,nullptr);
}
float length(const char16_t *name) {
    const auto *l=&table.at(name);
    Voice v{};
    std::memcpy(&v,&l,sizeof l);
    return length_of(l->id,&v,nullptr);
}
int lifecycle(const fs::path &root) {
    auto &s=mod();
    connect_fake(s);
    made.store(&s);
    const auto hit=number(u"chr_a_hit_event"),other=number(u"chr_b_hit_event");

    // Nothing has to follow, so nothing is stepped into.
    use(s,"[voices]\n");
    tick(nullptr,0);
    speak(u"chr_a_hit");
    CHECK(told.empty() && played.size()==1 && !s.device.attached() && status().shortLines=="idle" && status().heard==std::vector<std::string>{"chr_a"});
    CHECK(status().language=="chinese" && status().state=="active");

    use(s,"[voices]\nchr_a=japanese\n");
    tick(nullptr,0);
    CHECK(told==(std::vector<std::pair<std::u16string,int>>{{u"chr_a",Japanese}}) && s.device.attached() && engineFiles.files!=files);
    // The line of the time before goes, and only if it is idle.
    speak(u"chr_a_hit");
    CHECK(dropped.empty() && played.size()==2);
    idle={hit,other};
    speak(u"chr_a_hit");
    speak(u"chr_b_hit");
    CHECK(dropped==std::vector<uint32_t>{hit} && idle==std::set<uint32_t>{other} && played.size()==4 && s.reread==1);
    CHECK(length(u"chr_a_hit")==3 && length(u"chr_a_talk")==7 && length(u"chr_b_hit")==9 && status().shortLines=="following");
    // Long lines go on, short ones stay.
    use(s,"[voices]\nshort_lines=off\nchr_a=japanese\n");
    tick(nullptr,0);
    CHECK(length(u"chr_a_hit")==1 && length(u"chr_a_talk")==7 && status().shortLines=="off" && !s.lines.active());

    // A package, read in the background.
    fixture::zip(root/"Voices"/"p.bevoice",{{"manifest.json",fixture::bytes(fixture::manifest("x",{{"chr_a","chr_a_hit","a.wem","4.5"},{"chr_a","chr_a_talk","a.wem","6.5"},
        {"chr_a","chr_a_gone","a.wem"},{"chr_z","chr_b_hit","a.wem"},{"chr_c","chr_c_cry","a.wem"},{"chr_z","chr_c_cry","a.wem"}}))},{"a.wem",fixture::wem(90)}});
    fixture::zip(root/"Voices"/"spare.bevoice",{{"manifest.json",fixture::bytes(fixture::manifest("y",{{"chr_a","chr_a_hit","a.wem"}}))}});
    const auto settings=[&](const char *t) {std::ofstream(root/"efmr-voices.ini")<<t;};
    std::ostringstream log;
    settings("[voices]\nshort_lines=off\nchr_a=japanese\n[packs]\np.bevoice=on\nnone.bevoice=on\n");
    configure(root,log);
    const auto shelved=[&](size_t n) {
        for (int i=0;i<500;++i) {
            {
                std::lock_guard lock(s.guard);
                if (s.shelf->all.size()==n) return true;
            }
            Sleep(10);
        }
        return false;
    };
    CHECK(shelved(3));
    tick(nullptr,0);
    auto now=status();
    CHECK(now.packages.size()==3 && now.packages[0].file=="p.bevoice" && now.packages[0].enabled && now.packages[0].entries==6 && now.packages[0].recognised==3 && now.packages[0].used==3);
    CHECK(now.packages[1].file=="none.bevoice" && now.packages[1].error=="not found" && now.packages[2].file=="spare.bevoice" && !now.packages[2].enabled && now.packages[2].entries==1);
    CHECK(length(u"chr_a_hit")==4.5f && length(u"chr_a_talk")==6.5f && s.lines.bank(hit) && s.lines.bank(hit)->custom && s.lines.bank(number(u"chr_c_cry")));
    // The same packages again change nothing.
    std::shared_ptr<const Table> before=s.table;
    configure(root,log);
    Sleep(200);
    tick(nullptr,0);
    CHECK(s.table==before);
    report(log);
    CHECK(log.str().find("Voice package \"p.bevoice\" id=x version=\"1\" entries=6 readable=5 recognised=3 used=3\n")!=std::string::npos);
    CHECK(log.str().find("Voice package \"none.bevoice\" unusable: not found\n")!=std::string::npos && log.str().find("\"spare.bevoice\" id=y version=\"1\" entries=1 off\n")!=std::string::npos);
    CHECK(log.str().find(" packages=1 lines=3 supplied=0")!=std::string::npos);

    // Off. Who was told goes back, and the line goes before it is heard again.
    s.lines.opened(hit,{Chinese,s.lines.bank(hit)->custom},false);
    settings("[voices]\nenabled=off\n");
    configure(root,log);
    told.clear();dropped.clear();idle={hit};
    tick(nullptr,0);
    CHECK(told==(std::vector<std::pair<std::u16string,int>>{{u"chr_a",Chinese}}) && length(u"chr_a_hit")==1 && length(u"chr_a_talk")==5);
    speak(u"chr_a_hit");
    CHECK(dropped==std::vector<uint32_t>{hit} && status().state=="off" && status().packages.empty());

    // The player changes the language while it is on, and back.
    use(s,"[voices]\nchr_a=japanese\n");
    tick(nullptr,0);
    CHECK(s.lines.before(hit,"chr_a"));
    s.lines.opened(hit,{Japanese,0},true);
    current=Japanese;
    tick(nullptr,0);
    CHECK(!s.lines.before(hit,"chr_a") && !s.lines.active() && length(u"chr_a_hit")==3);
    current=Chinese;
    tick(nullptr,0);
    CHECK(s.lines.before(hit,"chr_a") && length(u"chr_a_hit")==3);

    // What the game throws stays here, and its line is played all the same.
    const auto failures=s.failures.load();
    throwing=true;
    CHECK(!lips_in(s,text(u"chr_a_hit"),nullptr) && s.failures==failures+1);
    s.event.fn=[](Object,const void *)->uint32_t {throw 1;};
    const auto plays=played.size();
    speak(u"chr_a_hit");
    CHECK(s.failures==failures+2 && played.size()==plays+1);
    // Another thread of the game gets what it would have had.
    std::thread([&] {speak(u"chr_a_hit");}).join();
    CHECK(played.size()==plays+2 && s.elsewhere==1);
    return 0;
}
}
int main() {
    const auto root=fs::absolute("voices-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root/"Voices");
    if (lifecycle(root)) return 1;
    std::cout<<"voice module checks passed\n";
    return 0;
}
