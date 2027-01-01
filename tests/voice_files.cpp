#include "voice_fixture.h"
#include "game/voice_files.h"
#include <atomic>
#include <iostream>
#include <map>
#include <random>
#include <thread>

using namespace ef;
using namespace ef::voices;
using device::Flags;using device::File;using device::Open;using device::Transfer;using device::Item;
namespace fs=std::filesystem;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return 1;}} while(0)
namespace {
using fixture::Bytes;
constexpr uint32_t vorbis=0x40001,eventBank=0x1e,package=1;
constexpr uint16_t ids[]={3,4,5,6}; // of the languages
// The engine's side: a device with packages, and what it does with them.
struct Engine {
    device::Object object{};
    device::Name names[5]{};
    void *files[16]{},*hook[16]{};
    std::mutex lock;        // the engine's own
    std::map<std::pair<uint32_t,uint16_t>,Bytes> banks,media;
    std::map<std::pair<std::string,uint16_t>,Bytes> external;
    std::atomic<int> live{};
    std::atomic<size_t> piece=64;
} *engine;
struct Held : File {const Bytes *content{};};
Engine &of(void *) {return *engine;}
File *create(device::Object *,const File *) {
    ++engine->live;
    auto *f=new Held;
    f->device=~0u;
    f->blockSize=1;
    return f;
}
int find(device::Object *o,Open *q,File **out) {
    auto &e=of(o);
    const auto lang=q->flags->localised?o->current:uint16_t(0);
    const Bytes *found{};
    if (q->flags->company) {
        std::string name;
        for (const auto *c=q->name;c && *c;++c) name+=char(*c);
        if (const auto it=e.external.find({name,lang});it!=e.external.end()) found=&it->second;
    } else {
        auto &all=q->flags->codec==eventBank?e.banks:e.media;
        if (const auto it=all.find({q->number,lang});it!=all.end()) found=&it->second;
    }
    if (!found) return device::NotFound;
    *out=create(o,nullptr);
    (*out)->size=int64_t(found->size());
    (*out)->block=10;
    (*out)->blockSize=16;
    (*out)->packed=1;
    (*out)->package=&engine;
    static_cast<Held *>(*out)->content=found;
    return device::Success;
}
int close(void *,File *f) {
    if (!f->package && !CloseHandle(f->handle)) std::abort();
    --engine->live;
    delete static_cast<Held *>(f);
    return device::Success;
}
void read(void *,uint32_t n,Item *items) {
    for (uint32_t i=0;i<n;++i) {
        auto &t=*items[i].transfer;
        const auto *f=items[i].file;
        if (f->package) {
            // The position counts from the start of the package.
            const auto at=size_t(t.position-f->block*f->blockSize);
            const auto &data=*static_cast<const Held *>(f)->content;
            std::copy_n(data.begin()+ptrdiff_t(at),std::min<size_t>(t.size,data.size()-at),static_cast<uint8_t *>(t.data));
            t.done(&t,device::Success);
            continue;
        }
        OVERLAPPED o{};
        DWORD got{};
        o.Offset=DWORD(t.position);
        o.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        const bool ok=ReadFile(f->handle,t.data,t.size,nullptr,&o) || GetLastError()==ERROR_IO_PENDING;
        const bool done=ok && GetOverlappedResult(f->handle,&o,&got,TRUE);
        CloseHandle(o.hEvent);
        t.done(&t,done?device::Success:2);
    }
}
// As the engine does: open, read in pieces, close.
std::optional<Bytes> whole(const wchar_t *name,uint32_t number,uint32_t codec,bool localised,uint32_t company=0) {
    Flags flags;
    flags.company=company;flags.codec=codec;flags.localised=localised;
    Open q;
    q.name=name;q.number=number;q.flags=&flags;
    File *f{};
    {
        std::lock_guard lock(engine->lock);
        const auto look=reinterpret_cast<device::FindFile>(engine->object.files[device::Find]);
        if (look(&engine->object,&q,&f)!=device::Success) return {};
    }
    Bytes out(size_t(f->size));
    static thread_local int finished;
    void *self=&engine->object.hook;
    const size_t piece=engine->piece;
    for (size_t at=0;at<out.size();at+=piece) {
        Transfer t;
        t.position=f->block*f->blockSize+at;
        t.size=t.requested=uint32_t(std::min(piece,out.size()-at));
        t.data=out.data()+at;
        t.cookie=&finished;
        t.done=[](Transfer *d,int result) {if (d->cookie!=&finished) std::abort();finished=result;};
        Item item{f,0,&t};
        finished=0;
        reinterpret_cast<device::ReadFiles>(engine->object.hook[device::Read])(self,1,&item);
        if (finished!=device::Success) return {};
    }
    reinterpret_cast<device::CloseFile_>(engine->object.hook[device::Close])(self,f);
    return out;
}
// The sounds and recordings in memory, and the game that keeps its events.
struct Game {
    struct Sound {uint32_t source{},size{};uint8_t stream{};int users{};};
    struct Loaded {Bytes data;int users{};};
    struct Event {std::vector<uint32_t> objects,sources;bool busy{};};
    std::map<uint32_t,Sound> sounds;
    std::map<uint32_t,Loaded> media;
    std::map<uint32_t,Event> events;
    bool failed{};
    void load(uint32_t event) {
        const auto data=whole(nullptr,event,eventBank,true);
        failed=!data;
        if (!data) return;
        auto &e=events[event];
        BankReader bank;
        std::vector<BankSound> all;
        bank.found=[&](const BankSound &s) {all.push_back(s);};
        auto copy=*data;
        bank.feed(0,copy.data(),copy.size());
        size_t at=0;
        for (const auto &s:all) {
            // Its size in memory comes behind the recording.
            while (std::memcmp(&copy[at],&s.object,4)) ++at;
            uint32_t size;
            std::memcpy(&size,&copy[at+13],4);
            auto &sound=sounds[s.object];
            sound={s.source,size,s.stream,sound.users+1};
            e.objects.push_back(s.object);
            if (s.stream==2) continue;
            auto &m=media[s.source];
            if (!m.users) {
                const auto got=whole(nullptr,s.source,s.encoding(),true);
                // The engine wants as many bytes as the bank says.
                if (!got || got->size()!=size) {failed=true;continue;}
                m.data=*got;
            }
            ++m.users;
            e.sources.push_back(s.source);
        }
    }
    bool drop(uint32_t event) {
        const auto it=events.find(event);
        if (it==events.end() || it->second.busy) return false;
        for (auto o:it->second.objects) if (!--sounds[o].users) sounds.erase(o);
        for (auto m:it->second.sources) if (!--media[m].users) media.erase(m);
        events.erase(it);
        return true;
    }
    // What is heard, one for each sound.
    std::vector<Bytes> play(Lines &lines,uint32_t event,std::string_view speaker) {
        for (auto old:lines.outdated()) if (drop(old)) lines.dropped(old);
        if (lines.before(event,speaker) && drop(event)) lines.dropped(event);
        if (!events.contains(event)) load(event);
        std::vector<Bytes> out;
        for (auto o:events[event].objects) {
            const auto &s=sounds[o];
            if (s.stream==2) out.push_back(whole(nullptr,s.source,Vorbis,true).value_or(Bytes{}));
            else out.push_back(media.contains(s.source)?media[s.source].data:Bytes{});
        }
        return out;
    }
};
std::shared_ptr<const Table> shelf(const fs::path &path,const std::vector<fixture::Entry> &entries,std::vector<fixture::Packed> files,const std::map<std::string,Known> &known) {
    files.push_back({"manifest.json",fixture::bytes(fixture::manifest("x",entries))});
    fixture::zip(path,files);
    Matching m({read_pack(path,true)});
    while (const auto *r=m.next()) m.answer(known.at(r->voice));
    return m.finish();
}
int scratch_files() {
    wchar_t folder[MAX_PATH+1];
    GetTempPathW(MAX_PATH,folder);
    int n=0;
    for (const auto &e:fs::directory_iterator(folder)) n+=e.path().filename().wstring().starts_with(L"efv");
    return n;
}
// `same`: the recordings of a line have one number in every language.
int run(bool same,const fs::path &root) {
    Engine e;
    engine=&e;
    const wchar_t *folders[]={L"sfx",L"chinese",L"english",L"japanese",L"korean"};
    for (int i=0;i<5;++i) {
        wcscpy_s(e.names[i].text,folders[i]);
        e.names[i].id=i?ids[i-1]:uint16_t(0);
    }
    e.files[device::Create]=reinterpret_cast<void *>(&create);e.files[device::Find]=reinterpret_cast<void *>(&find);
    e.hook[device::Close]=reinterpret_cast<void *>(&close);e.hook[device::Read]=reinterpret_cast<void *>(&read);
    e.object.files=e.files;e.object.hook=e.hook;e.object.names=e.names;e.object.count=5;e.object.device=2;
    e.object.current=ids[Chinese];
    InitializeCriticalSection(&e.object.lock);

    // Two lines of one character that share a sound, and one of another.
    const auto source=[&](uint32_t line,int language) {return line*10+(same?0:uint32_t(language)+1);};
    const auto spoken=[](uint32_t line,int language) {return fixture::wem(100+line*20+size_t(language)*7,0xffff,uint8_t(line*8+size_t(language)));};
    constexpr uint32_t hit=71,cry=72,other=73;
    for (int i=0;i<LanguageCount;++i) {
        const auto sound=[&](uint32_t line,uint8_t stream=0) {
            e.media[{source(line,i),ids[i]}]=spoken(line,i);
            return fixture::Sound{line,vorbis,source(line,i),stream==2?0:uint32_t(spoken(line,i).size()),stream};
        };
        e.banks[{hit,ids[i]}]=fixture::bank({sound(1),sound(2),sound(3,2)});
        // Korean has no such line.
        if (i!=Korean) e.banks[{cry,ids[i]}]=fixture::bank({sound(2),sound(4)});
        e.banks[{other,ids[i]}]=fixture::bank({sound(5)});
    }
    e.banks[{90u,uint16_t(0)}]=fixture::bank({{900,vorbis,9000,60}});
    const std::string talk="voice/chinese/v1/characters/chr_a/chr_a_talk.wem";
    e.external[{talk,uint16_t(0)}]=fixture::wem(90);
    const auto says=[&](std::vector<uint32_t> lines,int language) {
        std::vector<Bytes> out;
        for (auto l:lines) out.push_back(spoken(l,language));
        return out;
    };

    Lines lines;
    // The engine keeps the address until it ends, and so does the module.
    static std::vector<std::unique_ptr<device::Device>> devices;
    auto &d=*devices.emplace_back(std::make_unique<device::Device>(lines));
    const std::array<std::string,LanguageCount> names{"chinese","english","japanese","korean"};
    std::string missing;
    // Another language is in use than the game says.
    CHECK(!d.attach(&e.object,names,Japanese,missing) && !missing.empty() && e.object.files==e.files);
    CHECK(d.attach(&e.object,names,Chinese,missing) && d.attached() && e.object.files!=e.files);
    const auto plan=[&](int current,std::vector<Choice> speakers,std::shared_ptr<const Table> t={}) {
        lines.plan({int8_t(current),std::move(speakers),{true,false,true,true},std::move(t)});
    };
    CHECK(d.contains(hit) && !d.contains(12345) && !e.live);
    Game g;
    plan(Chinese,{});
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Chinese) && !lines.counts().translated);
    // In memory already, so it is read again.
    plan(Chinese,{{"chr_a",Japanese}});
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese) && g.play(lines,cry,"chr_a")==says({2,4},Japanese));
    CHECK(g.play(lines,other,"chr_b")==says({5},Chinese) && e.object.current==ids[Chinese]);
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese) && lines.counts().translated==2);
    // What belongs to no language is found as before, also if it is missing.
    CHECK(whole(nullptr,90,eventBank,false) && !whole(nullptr,90,eventBank,true) && !whole(nullptr,12345,Vorbis,true) && !whole(nullptr,12345,Vorbis,false));
    // Korean lacks one line, which then stays Chinese.
    plan(Chinese,{{"chr_a",Korean}});
    CHECK(g.play(lines,cry,"chr_a")==says({2,4},Chinese) && g.play(lines,cry,"chr_a")==says({2,4},Chinese));
    // With one number for both, a recording they share can only be there once.
    if (same) g.drop(cry);
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Korean));
    // While it is being played it cannot go. The next time it can.
    g.events[hit].busy=true;
    plan(Chinese,{{"chr_a",Japanese}});
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Korean));
    g.events[hit].busy=false;
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese));
    // The player turns to Japanese, and the game drops everything.
    for (auto x:{hit,cry,other}) g.drop(x);
    e.object.current=ids[Japanese];
    plan(Japanese,{{"chr_a",Chinese}});
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Chinese) && g.play(lines,other,"chr_b")==says({5},Japanese));
    // Off again.
    plan(Japanese,{});
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese) && g.play(lines,cry,"chr_a")==says({2,4},Japanese));
    plan(Japanese,{});
    CHECK(!lines.active());

    // Recordings of a package, stored and streamed.
    const int before=scratch_files();
    const auto mine=fixture::wem(5000,0xffff,77),long_=fixture::wem(700,0xffff,99);
    const std::map<std::string,Known> known{{"chr_a_hit",{Known::Event,hit,"",1}},{"chr_a_talk",{Known::File,0,"v1/characters/chr_a/chr_a_talk.wem",2}}};
    const std::vector<fixture::Entry> entries{{"chr_a","chr_a_hit","a.wem"},{"chr_a","chr_a_talk","b.wem"}};
    auto t=shelf(root/"p.bevoice",entries,{{"a.wem",mine},{"b.wem",long_}},known);
    plan(Japanese,{{"chr_a",Chinese}},t);
    const std::vector<Bytes> all{mine,mine,mine};
    for (size_t piece:{64,1,7,4096}) {
        g.drop(hit);
        e.piece=piece;
        CHECK(g.play(lines,hit,"chr_a")==all && !g.failed);
    }
    e.piece=64;
    CHECK(whole(L"Voice/japanese/v1/characters/chr_a/chr_a_talk.wem",~0u,Vorbis,false,package)==long_);
    CHECK(whole(L"voice/chinese/v1/characters/chr_b/chr_a_talk.wem",~0u,Vorbis,false,package)==std::nullopt);
    CHECK(lines.counts().supplied==9 && lines.refusals().empty());
    // The cry shares a sound with the line that was changed.
    CHECK(g.play(lines,cry,"chr_a")==says({2,4},Chinese));
    CHECK(g.play(lines,hit,"chr_a")==all && g.play(lines,cry,"chr_a")==says({2,4},Chinese));

    // The package goes while the line is in memory.
    plan(Japanese,{{"chr_a",Chinese}});
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Chinese) && whole(L"voice/chinese/v1/characters/chr_a/chr_a_talk.wem",~0u,Vorbis,false,package)==fixture::wem(90));
    // Recordings in another encoding, and a damaged one.
    t=shelf(root/"q.bevoice",entries,{{"a.wem",fixture::wem(300,0x3041)},{"b.wem",fixture::wem(300,0x3041)}},known);
    plan(Japanese,{},t);
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese));
    CHECK(whole(L"voice/chinese/v1/characters/chr_a/chr_a_talk.wem",~0u,Vorbis,false,package)==fixture::wem(90));
    auto why=lines.refusals();
    CHECK(why.size()==2 && why[0].find("encoded as Opus, but the game has Vorbis")!=std::string::npos && !lines.seconds(1));
    t=shelf(root/"r.bevoice",entries,{{"a.wem",mine,0,0,99},{"b.wem",long_}},known);
    plan(Japanese,{},t);
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese) && lines.refusals()==std::vector<std::string>{"r.bevoice chr_a_hit: the file is damaged"});
    CHECK(whole(L"voice/chinese/v1/characters/chr_a/chr_a_talk.wem",~0u,Vorbis,false,package)==long_);
    // Changed behind our back.
    t=shelf(root/"s.bevoice",entries,{{"a.wem",mine},{"b.wem",long_}},known);
    fixture::zip(root/"s.bevoice",{{"a.wem",long_}});
    plan(Japanese,{},t);
    CHECK(g.play(lines,hit,"chr_a")==says({1,2,3},Japanese) && lines.refusals().size()==1);

    // The engine reads on a thread of its own while the plan changes.
    const auto good=shelf(root/"u.bevoice",entries,{{"a.wem",mine},{"b.wem",long_}},known);
    std::atomic<bool> stop{};
    std::atomic<int> wrong{};
    std::thread reader([&] {
        while (!stop) {
            const auto got=whole(nullptr,other,eventBank,true);
            if (!got || !whole(nullptr,source(5,Japanese),Vorbis,true)) ++wrong;
        }
    });
    std::mt19937 random(7);
    for (int i=0;i<300;++i) {
        const int pick=int(random()%4);
        plan(Japanese,pick==1?std::vector<Choice>{{"chr_a",Chinese}}:std::vector<Choice>{},pick==2?good:nullptr);
        wrong+=g.play(lines,hit,"chr_a")!=(pick==1?says({1,2,3},Chinese):pick==2?all:says({1,2,3},Japanese));
        if (i%3==0) d.tidy();
    }
    stop=true;
    reader.join();
    CHECK(!wrong);
    // No file stays open, and none of the temporary ones is left.
    for (auto x:{hit,cry,other}) g.drop(x);
    d.tidy();
    CHECK(!e.live && g.sounds.empty() && g.media.empty() && d.failures()==2 && scratch_files()==before);
    return 0;
}
}
int main() {
    const auto root=fs::absolute("voice-files-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root);
    std::string missing;
    // No sound engine in this process.
    CHECK(!device::locate(reinterpret_cast<const void *>(&create),missing) && missing=="AkSoundEngine.dll");
    for (const bool same:{false,true}) if (run(same,root)) {std::cerr<<(same?"one number\n":"a number for each language\n");return 1;}
    std::cout<<"voice file checks passed\n";
}
