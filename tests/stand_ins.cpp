#include "fake_engine.h"
#include "game/stand_ins.cpp"
#include <algorithm>
#include <iostream>
#include <set>

using namespace ef;
using namespace ef::stand_ins;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
// What a copy consists of. Each part is an object of its own.
enum Kind {ColliderPart,BodyPart,SolverPart,AnimatorPart,RendererPart,GroupPart,KindCount};
struct Model;
struct Part : fake::Object {Model *model{};bool on=true;int value=-1;bool controller=true;};
struct Model : fake::Object {
    std::string path;
    bool active=true,destroyed{},copy{};
    int file{};
    std::vector<Part *> parts[KindCount];
};
struct File {int id{};std::string path;bool done{},error{},open{},throws{};Model *prefab{};};
std::vector<File> files;
std::vector<Model *> copies;
std::vector<std::string> events;
std::set<std::string> known{"chr_a","chr_b","chr_empty"};
int types[KindCount+1];
bool copyThrows{},prepareThrows{};
std::u16string text;
struct Array {void *header[3]{};size_t count{};void *items[8]{};};
static_assert(offsetof(Array,count)==0x18);

Model *build(const std::string &path) {
    auto *m=new Model;
    m->path=path;
    for (int k=0;k<KindCount;++k) for (int i=0;i<2;++i) {
        if (k==AnimatorPart && (i || path=="chr_empty")) continue;
        auto *p=new Part;
        p->model=m;
        m->parts[k].push_back(p);
    }
    return m;
}
Model *model(void *o) {return static_cast<Model *>(static_cast<fake::Object *>(o));}
Part *part(void *o) {return static_cast<Part *>(static_cast<fake::Object *>(o));}
void *object(fake::Object *o) {return o;}
std::string stem(const std::u16string &path) {
    std::string s;
    for (const auto c:path) s+=char(c);
    const auto slash=s.rfind('/');
    s=s.substr(slash+1);
    return s.substr(0,s.find("_postmodel.prefab"));
}

void connect_fake(engine::Live &live,Troupe &t) {
    fake::bind(live.api);
    live.cachedPtr=fake::cachedPtr;
    live.keep=live.api.gchandle_new_weakref;
    live.api.string_new=[](const char *s)->void * {
        const std::string plain(s);
        text.assign(plain.begin(),plain.end());
        return &text;
    };
    auto &c=t.calls;
    c.exists.fn=[](Object path,uint8_t category,const void *) {
        const auto &s=*static_cast<std::u16string *>(path);
        return !category && s.starts_with(u"assets/beyond/dynamicassets/gameplay/actors/postmodels/characters/") && known.contains(stem(s));
    };
    c.hash.fn=[](Object path,const void *) {
        files.push_back({int(files.size())+1,stem(*static_cast<std::u16string *>(path))});
        return asset::PathHash{int64_t(files.size())};
    };
    c.load.fn=[](asset::PathHash hash,Object type,uint8_t,const void *) {
        auto &f=files[size_t(hash.hash-1)];
        f.open=type==&types[KindCount];
        asset::Handle h{};
        h.assetProxy=f.id;
        return h;
    };
    const auto file=[](asset::Handle *h)->File & {return files[size_t(h->assetProxy-1)];};
    static const auto of=file;
    c.done.fn=[](asset::Handle *h,const void *) {if (of(h).throws) throw 1;return of(h).done;};
    c.failed.fn=[](asset::Handle *h,const void *) {return of(h).error;};
    c.get.fn=[](asset::Handle *h,const void *)->Object {
        auto &f=of(h);
        if (!f.prefab) {f.prefab=build(f.path);f.prefab->file=f.id;}
        return object(f.prefab);
    };
    c.dispose.fn=[](asset::Handle *h,const void *) {
        auto &f=of(h);
        // Released once, and never while a copy of it lives.
        const bool used=std::any_of(copies.begin(),copies.end(),[&](const Model *m) {return m->file==f.id && m->native && !m->destroyed;});
        events.push_back(f.open && !used?"dispose "+f.path:"bad dispose");
        f.open=false;
    };
    c.copy.fn=[](Object prefab,motion::Vec3,motion::Quat,const void *)->Object {
        if (copyThrows) throw 1;
        auto *m=build(model(prefab)->path);
        m->copy=true;
        m->file=model(prefab)->file;
        copies.push_back(m);
        events.push_back("copy "+m->path);
        return object(m);
    };
    c.destroy.fn=[](Object o,const void *) {
        events.push_back(model(o)->copy && !model(o)->destroyed && model(o)->native?"destroy "+model(o)->path:"bad destroy");
        model(o)->destroyed=true;
    };
    c.setActive.fn=[](Object o,bool on,const void *) {model(o)->active=on;};
    c.componentsIn.fn=[](Object o,Object type,bool inactive,const void *)->Object {
        static Array a;
        a.count=0;
        if (prepareThrows) throw 1;
        for (auto *p:model(o)->parts[static_cast<int *>(type)-types]) if (inactive) a.items[a.count++]=object(p);
        return &a;
    };
    c.transform.fn=[](Object o,const void *)->Object {return o;};
    c.gameObject.fn=[](Object o,const void *)->Object {return o;};
    c.setPose.fn=[](Object o,motion::Vec3 p,motion::Quat,const void *) {events.push_back("place "+model(o)->path+" "+std::to_string(int(p.x)));};
    c.enableCollider.fn=c.enable.fn=[](Object o,bool on,const void *) {part(o)->on=on;};
    c.setKinematic.fn=[](Object o,bool on,const void *) {part(o)->value=on;};
    c.setRootMotion.fn=[](Object,bool,const void *) {};
    c.setController.fn=[](Object o,Object controller,const void *) {part(o)->controller=controller!=nullptr;};
    c.setCulling.fn=c.forceLod.fn=c.setLayer.fn=[](Object o,int32_t v,const void *) {part(o)->value=v;};
    c.layer.fn=[](Object,const void *) {return 9;};
    c.mask.fn=[](Object,const void *) {return 5u;};
    c.setMask.fn=[](Object,uint32_t,const void *) {};
    c.colliderType=&types[ColliderPart];c.bodyType=&types[BodyPart];c.animatorType=&types[AnimatorPart];
    c.rendererType=&types[RendererPart];c.groupType=&types[GroupPart];c.prefabType=&types[KindCount];
    c.solverTypes={&types[SolverPart]};
}

int run() {
    engine::Live live;
    Troupe t;
    connect_fake(live,t);
    uint64_t now=1000;
    const auto step=[&](int times=1) {while (times--) t.step(live,now+=16);};
    const auto count=[&](const std::string &e) {return std::count(events.begin(),events.end(),e);};
    const auto open=[&] {return std::count_if(files.begin(),files.end(),[](const File &f) {return f.open;});};
    const auto alive=[&] {return std::count_if(copies.begin(),copies.end(),[](const Model *m) {return !m->destroyed && m->native;});};
    const auto clean=[&] {return t.empty() && !open() && !alive() && !count("bad dispose") && !count("bad destroy") && fake::handles().empty();};

    // Nothing was asked for: no work and nothing to let go of.
    CHECK(t.empty() && t.settled());
    step();
    t.dismiss(live);
    CHECK(events.empty() && clean());

    // Two copies come one per frame, hidden, with nothing left that acts on
    // its own. An unknown name fails without a load.
    const auto look=t.look(object(new Part));
    CHECK(look.layer==9 && look.mask==5);
    const std::string names[]={"CHR_A_postmodel","chr_none_postmodel","chr_b_postmodel"};
    t.call(live,names,look,now);
    CHECK(open()==2 && !t.settled() && t.actors()[1].phase==Troupe::Failed && std::string(t.actors()[1].why)=="no such character");
    step(3);
    CHECK(copies.empty() && !t.settled());
    for (auto &f:files) f.done=true;
    step();
    CHECK(copies.size()==1 && !t.settled());
    step();
    CHECK(copies.size()==2 && t.settled() && t.counts.copies==2);
    for (const auto *m:copies) {
        CHECK(!m->active);
        for (const auto *p:m->parts[ColliderPart]) CHECK(!p->on);
        for (const auto *p:m->parts[SolverPart]) CHECK(!p->on);
        for (const auto *p:m->parts[BodyPart]) CHECK(p->value==1);
        for (const auto *p:m->parts[RendererPart]) CHECK(p->value==9);
        for (const auto *p:m->parts[GroupPart]) CHECK(p->value==0);
        for (const auto *p:m->parts[AnimatorPart]) CHECK(p->on && !p->controller && p->value==0);
    }
    t.show(live,0);
    t.show(live,1); // the one that could not come
    t.place(live,2,{{7,0,0}});
    CHECK(copies[0]->active && !copies[1]->active && count("place chr_b 7")==1);
    // The end destroys at once and lets go of the files some frames later.
    t.dismiss(live);
    CHECK(!alive() && open()==2 && !t.empty() && t.settled());
    step(2);
    CHECK(open()==2);
    step(4);
    CHECK(clean() && t.counts.released==2 && t.counts.destroyed==2);

    // Called off in every phase: while it loads, when it has loaded, and
    // twice in a row.
    files.clear();
    const std::string one[]={"chr_a_postmodel"};
    t.call(live,one,look,now);
    t.dismiss(live);
    CHECK(clean());
    t.call(live,one,look,now);
    files.back().done=true;
    t.dismiss(live);
    t.dismiss(live);
    step(8);
    CHECK(clean() && copies.size()==2);
    // A new call lets the old ones go first.
    t.call(live,one,look,now);
    files.back().done=true;
    step();
    CHECK(alive()==1);
    t.call(live,one,look,now);
    CHECK(!alive() && open()==2);
    files.back().done=true;
    step(8);
    CHECK(alive()==1 && open()==1);
    // The scene went away with the copy in it. Only the file is left.
    const auto destroyed=std::count_if(events.begin(),events.end(),[](const auto &e) {return e.starts_with("destroy");});
    copies.back()->native=nullptr;
    t.show(live,0);
    t.place(live,0,{{3,0,0}});
    CHECK(!count("place chr_a 3"));
    t.dismiss(live);
    step(8);
    CHECK(clean() && std::count_if(events.begin(),events.end(),[](const auto &e) {return e.starts_with("destroy");})==destroyed);

    // Everything that can go wrong leaves nothing behind.
    for (int fault=0;fault<6;++fault) {
        const std::string who[]={fault==5?"chr_empty_postmodel":"chr_a_postmodel"};
        t.call(live,who,look,now);
        auto &f=files.back();
        f.done=fault>2;
        f.error=fault==0;
        f.throws=fault==1;
        copyThrows=fault==3;
        prepareThrows=fault==4;
        if (fault==2) now+=31000;
        step(2);
        copyThrows=prepareThrows=false;
        CHECK(t.settled() && t.actors()[0].phase==Troupe::Failed && !alive());
        step(6);
        CHECK(!open());
        t.dismiss(live);
        CHECK(clean());
    }
    // No more than the limit, and nobody in a game that lacks something.
    const std::string many[]={"chr_a","chr_a","chr_a","chr_a","chr_a","chr_a"};
    std::vector<std::string> crowd;
    for (const auto &m:many) crowd.push_back(m+"_postmodel");
    t.call(live,crowd,look,now);
    CHECK(t.actors().size()==motion::maxStandIns && open()==int(motion::maxStandIns));
    for (auto &f:files) f.done=true;
    step(6);
    CHECK(alive()==int(motion::maxStandIns));
    t.dismiss(live);
    step(6);
    CHECK(clean());
    return 0;
}
}
int main() {
    const int line=run();
    if (!line) std::cout<<"stand-in checks passed\n";
    return line;
}
