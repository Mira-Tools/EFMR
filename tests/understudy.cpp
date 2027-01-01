#include "fake_engine.h"
#include "game/stand_ins.cpp"
#include "game/understudy.cpp"
#include "game/login.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

using namespace ef;
using namespace ef::login;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";explain();return 1;}} while(0)
namespace {
std::function<void()> explain=[] {};
// A title screen, the files behind it and the few things of Unity that are
// needed to play on it. Game object and transform are one object here.
enum Kind {ColliderPart,BodyPart,SolverPart,AnimatorPart,RendererPart,GroupPart,BonePart,KindCount};
struct Thing : fake::Object {
    Kind kind{};
    Thing *model{};
    // models
    std::vector<Thing *> children,parts[KindCount];
    Thing *parent{};
    bool active=true,copy{};
    std::string path;
    // parts
    bool on=true,events=true;
    int value=-1;
    void *controller{};
    camera::Vec3 at{};
    camera::Quat turn{0,0,0,1},local{0,0,0,1};
};
struct Motion : fake::Object {bool loops=true,human{},moves=true,spread{};float length=4;};
struct File {std::string path;bool open{},done{},error{},throws{};void *asset{};};
struct Stage {bool valid=true,playing{};Motion *clip{};Thing *animator{};double time{};};
struct Array {void *header[3]{};size_t count{};void *items[64]{};};
static_assert(offsetof(Array,count)==0x18 && offsetof(Array,items)==0x20);

int types[KindCount+3];
enum {PrefabType=KindCount,ControllerType,RootType};
std::vector<File> files;
std::vector<Stage> stages;
std::vector<Thing *> things;
std::set<std::string> exist;
std::map<std::string,std::vector<Motion *>> worldMotions,menuMotions;
std::map<void *,std::vector<Motion *>> controllers;
std::vector<std::u16string *> strings;
int gameState=10;
bool tablesRead{},autoDone=true,controllerMoves{};
std::vector<std::string> table{"chr_b","chr_a","chr_missing","Chr_Case"};
Thing *sceneRoot{};
// The n-th call from now on throws.
int faultIn=-1;
void call() {if (faultIn>=0 && !faultIn--) throw 1;}

std::u16string *text(std::string_view s) {return strings.emplace_back(new std::u16string(s.begin(),s.end()));}
std::string plain_text(void *s) {
    std::string out;
    for (const auto c:*static_cast<std::u16string *>(s)) out+=char(c);
    return out;
}
template<class T> T *as(void *o) {return static_cast<T *>(static_cast<fake::Object *>(o));}
Thing *thing(void *o) {return as<Thing>(o);}
void *object(fake::Object *o) {return o;}
Array *list(const std::vector<void *> &items) {
    static std::vector<Array *> all;
    auto *a=all.emplace_back(new Array);
    a->count=std::min<size_t>(items.size(),64);
    std::copy_n(items.begin(),a->count,a->items);
    return a;
}
Thing *part(Thing *model,Kind kind,const char *name="") {
    auto *p=new Thing;
    p->kind=kind;
    p->model=model;
    p->name.assign(name,name+std::string_view(name).size());
    model->parts[kind].push_back(p);
    return p;
}
Thing *build(const std::string &path) {
    auto *m=things.emplace_back(new Thing);
    m->path=path;
    for (const auto kind:{ColliderPart,BodyPart,SolverPart,GroupPart,RendererPart,RendererPart,AnimatorPart}) part(m,kind);
    // The built pose, arms to both sides.
    const struct {const char *name;camera::Vec3 at;} bones[]={{"Bip001_Pelvis",{0,1,0}},{"Bip001_L_Thigh",{-.1f,.95f,0}},{"Bip001_R_Thigh",{.1f,.95f,0}},
        {"Bip001_L_Foot",{-.1f,.1f,0}},{"Bip001_R_Foot",{.1f,.1f,0}},{"Bip001_L_Toe0",{-.1f,.03f,.1f}},{"Bip001_R_Toe0",{.1f,.03f,.1f}},
        {"Bip001_L_UpperArm",{-.2f,1.4f,0}},{"Bip001_R_UpperArm",{.2f,1.4f,0}},{"Bip001_L_Hand",{-.8f,1.4f,0}},{"Bip001_R_Hand",{.8f,1.4f,0}}};
    for (const auto &b:bones) part(m,BonePart,b.name)->at=b.at;
    return m;
}
Thing *bone(Thing *m,std::string_view name) {
    for (auto *b:m->parts[BonePart]) if (std::equal(b->name.begin(),b->name.end(),name.begin(),name.end())) return b;
    return nullptr;
}
void pose(Thing *m,bool spread) {
    for (const char *name:{"Bip001_L_UpperArm","Bip001_R_UpperArm"}) bone(m,name)->local=camera::axis_angle({0,0,1},70);
    bone(m,"Bip001_L_Hand")->at=spread?camera::Vec3{-.8f,1.4f,0}:camera::Vec3{-.3f,.8f,0};
    bone(m,"Bip001_R_Hand")->at=spread?camera::Vec3{.8f,1.4f,0}:camera::Vec3{.3f,.8f,0};
}
void destroy(Thing *m) {
    if (!m || !m->native) return;
    for (auto &kind:m->parts) for (auto *p:kind) p->native=nullptr;
    for (auto *c:m->children) destroy(c);
    m->native=nullptr;
}
bool lit(const Thing *m) {
    return m->native && m->active && std::any_of(m->parts[RendererPart].begin(),m->parts[RendererPart].end(),[](const Thing *r) {return r->on;});
}
File &file(asset::Handle *h) {return files[size_t(h->assetProxy-1)];}
Stage &stage(Graph *g) {return stages[size_t(reinterpret_cast<uintptr_t>(g->handle)-1)];}

void connect_fake(Live &live,Understudy &u) {
    fake::bind(live.api);
    live.cachedPtr=fake::cachedPtr;
    live.keep=live.api.gchandle_new_weakref;
    live.api.string_new=[](const char *s)->void * {return text(s);};
    live.object_class=[](void *o)->void * {return o;};
    // The table of characters, its map 16 bytes in.
    static struct {void *header[2]{};bool ready{};char map[64]{};} tableObject;
    static int tableSlot,dataSlot,animationSlot,manager;
    live.fields.field_static_get_value=[](void *slot,void *out) {
        void *value=slot==&tableSlot?static_cast<void *>(&tableObject):&manager;
        tableObject.ready=tablesRead;
        std::memcpy(out,&value,sizeof value);
    };
    live.fields.class_get_field_from_name=[](void *o,const char *name)->void * {return std::string_view(name)=="m_map"?o:nullptr;};
    live.fields.field_get_offset=[](void *) {return offsetof(decltype(tableObject),map);};
    auto &c=u.calls;
    c.table=&tableSlot;
    c.tableReady=offsetof(decltype(tableObject),ready);
    c.count.fn=[](const void *map,const void *) {call();return map==tableObject.map?int32_t(table.size()):-1;};
    c.key.fn=[](const void *,int32_t i,const void *)->Object {call();return text(table[size_t(i)]);};
    c.state.fn=[](const void *) {call();return gameState;};
    c.rootType=&types[RootType];
    c.transformType=&types[BonePart];
    c.findAll.fn=[](Object type,int32_t,const void *)->Object {
        call();
        return list(type==&types[RootType] && sceneRoot?std::vector<void *>{object(sceneRoot)}:std::vector<void *>{});
    };
    c.transform.fn=[](Object o,const void *)->Object {call();if (!o) throw 2;return o;};
    c.children.fn=[](Object o,const void *) {call();return int32_t(thing(o)->children.size());};
    c.child.fn=[](Object o,int32_t i,const void *)->Object {call();return object(thing(o)->children[size_t(i)]);};
    c.name.fn=[](Object o,const void *)->Object {call();return &static_cast<fake::Object *>(o)->name;};
    c.inScene.fn=[](Object o,const void *) {call();return thing(o)->active;};
    c.rendererOn.fn=[](Object o,const void *) {call();return thing(o)->on;};
    c.showRenderer.fn=[](Object o,bool on,const void *) {call();thing(o)->on=on;};
    c.events.fn=[](Object o,bool on,const void *) {call();thing(o)->events=on;};
    c.setParent.fn=[](Object o,Object to,bool,const void *) {
        call();
        thing(o)->parent=thing(to);
        thing(to)->children.push_back(thing(o));
    };
    c.culling.fn=[](Object o,const void *) {call();return thing(o)->value;};
    c.position.fn=[](Object o,const void *) {
        call();
        const auto *t=thing(o);
        return t->model?t->model->at+t->at:t->at;
    };
    c.rotation.fn=[](Object o,const void *) {call();return thing(o)->turn;};
    c.turn.fn=[](Object o,const void *) {call();return thing(o)->local;};
    c.update.fn=[](Object o,float,const void *) {call();if (thing(o)->controller && controllerMoves) pose(thing(o)->model,false);};
    c.graph.fn=[](Object,const void *) {
        call();
        stages.emplace_back();
        return Graph{reinterpret_cast<void *>(stages.size()),1};
    };
    c.valid.fn=[](Graph *g,const void *) {return stage(g).valid;};
    c.destroy.fn=[](Graph *g,const void *) {stage(g).valid=false;};
    c.play.fn=[](Graph *g,const void *) {call();stage(g).playing=true;};
    c.clock.fn=[](Graph *,int32_t mode,const void *) {call();if (mode!=2) throw 3;};
    c.playable.fn=[](Graph g,Object clip,const void *) {call();stage(&g).clip=as<Motion>(clip);return Playable{g.handle,1};};
    c.output.fn=[](Graph g,Object,Object animator,const void *) {call();stage(&g).animator=thing(animator);return Output{g.handle,1};};
    c.feed.fn=[](Output *o,Playable p,int32_t port,const void *) {call();if (o->handle!=p.handle || port) throw 4;};
    c.evaluate.fn=[](Graph *g,float,const void *) {
        call();
        auto &s=stage(g);
        if (s.playing && s.clip->moves && s.animator->on && s.animator->model->active) pose(s.animator->model,s.clip->spread);
    };
    c.time.fn=[](Playable *p,const void *) {return stages[size_t(reinterpret_cast<uintptr_t>(p->handle)-1)].time;};
    c.setTime.fn=[](Playable *p,double t,const void *) {stages[size_t(reinterpret_cast<uintptr_t>(p->handle)-1)].time=t;};

    auto &t=u.troupe.calls;
    t.exists.fn=[](Object path,uint8_t,const void *) {call();return exist.contains(plain_text(path));};
    t.hash.fn=[](Object path,const void *) {
        files.push_back({plain_text(path)});
        return asset::PathHash{int64_t(files.size())};
    };
    t.load.fn=[](asset::PathHash hash,Object type,uint8_t,const void *) {
        call();
        auto &f=files[size_t(hash.hash-1)];
        f.open=true;
        f.done=autoDone;
        if (type!=&types[f.path.ends_with(".controller")?int(ControllerType):int(PrefabType)]) throw 5;
        asset::Handle h{};
        h.assetProxy=int32_t(hash.hash);
        return h;
    };
    t.done.fn=[](asset::Handle *h,const void *) {call();if (file(h).throws) throw 1;return file(h).done;};
    t.failed.fn=[](asset::Handle *h,const void *) {return file(h).error;};
    t.get.fn=[](asset::Handle *h,const void *)->Object {
        call();
        auto &f=file(h);
        if (f.asset) return f.asset;
        const auto name=f.path.substr(f.path.rfind('/')+1);
        const auto stem=name.substr(0,name.find('.'));
        if (f.path.ends_with(".controller")) {
            auto *controller=new Thing;
            controllers[object(controller)]=worldMotions[stem];
            return f.asset=object(controller);
        }
        auto *prefab=build(stem);
        prefab->active=false;
        if (stem.ends_with("_uimodel")) {
            auto *controller=new Thing;
            controllers[object(controller)]=menuMotions[stem.substr(0,stem.size()-8)];
            prefab->parts[AnimatorPart][0]->controller=object(controller);
        }
        return f.asset=object(prefab);
    };
    t.dispose.fn=[](asset::Handle *h,const void *) {if (!file(h).open) throw 6;file(h).open=false;};
    t.copy.fn=[](Object prefab,motion::Vec3,motion::Quat,const void *)->Object {
        call();
        auto *m=build(thing(prefab)->path);
        m->copy=true;
        return object(m);
    };
    t.destroy.fn=[](Object o,const void *) {if (!thing(o)->copy) throw 7;destroy(thing(o));};
    t.setActive.fn=[](Object o,bool on,const void *) {call();thing(o)->active=on;};
    t.componentsIn.fn=[](Object o,Object type,bool inactive,const void *)->Object {
        call();
        if (!o || !inactive) throw 8;
        std::vector<void *> out;
        for (auto *p:thing(o)->parts[static_cast<int *>(type)-types]) out.push_back(object(p));
        return list(out);
    };
    t.transform.fn=[](Object o,const void *)->Object {call();if (!o) throw 9;return o;};
    t.gameObject.fn=[](Object o,const void *)->Object {call();return o;};
    t.setPose.fn=[](Object o,motion::Vec3 at,motion::Quat turn,const void *) {call();thing(o)->at=at;thing(o)->turn=turn;};
    t.enableCollider.fn=t.enable.fn=[](Object o,bool on,const void *) {call();thing(o)->on=on;};
    t.setController.fn=[](Object o,Object controller,const void *) {call();thing(o)->controller=controller;};
    t.setCulling.fn=[](Object o,int32_t v,const void *) {call();thing(o)->value=v;};
    t.layer.fn=[](Object,const void *) {return 11;};
    t.setLayer.fn=[](Object o,int32_t v,const void *) {call();thing(o)->value=v;};
    t.forceLod.fn=[](Object o,int32_t v,const void *) {call();thing(o)->value=v;};
    t.colliderType=&types[ColliderPart];t.bodyType=&types[BodyPart];t.animatorType=&types[AnimatorPart];
    t.rendererType=&types[RendererPart];t.groupType=&types[GroupPart];t.prefabType=&types[PrefabType];
    t.solverTypes={&types[SolverPart]};

    auto &r=u.repertoire.calls;
    r.data=&dataSlot;
    r.animations=&animationSlot;
    r.controllerType=&types[ControllerType];
    r.configPath=0;
    static std::string entity;
    r.entity.fn=[](Object,int32_t kind,Object name,Object *out,const void *) {
        call();
        entity=plain_text(name);
        *out=&entity;
        return kind==8 && worldMotions.contains(entity);
    };
    // The component starts with the string, as its offset says.
    r.component.fn=[](Object o,Object,const void *)->Object {
        call();
        static void *component;
        component=text("config/"+*static_cast<std::string *>(o));
        return &component;
    };
    r.config.fn=[](Object,asset::PathHash h,const void *)->Object {call();return text(files[size_t(h.hash-1)].path.substr(7));};
    r.controllerPath.fn=[](Object config,const void *) {
        call();
        files.push_back({"controllers/"+plain_text(config)+".controller"});
        return asset::PathHash{int64_t(files.size())};
    };
    r.controllerOf.fn=[](Object o,const void *)->Object {call();return thing(o)->controller;};
    r.clips.fn=[](Object o,const void *)->Object {
        call();
        std::vector<void *> out;
        for (auto *m:controllers[o]) out.push_back(m?object(m):nullptr);
        return list(out);
    };
    r.name=c.name;
    r.length.fn=[](Object o,const void *) {call();return as<Motion>(o)->length;};
    r.loops.fn=[](Object o,const void *) {call();return as<Motion>(o)->loops;};
    r.human.fn=[](Object o,const void *) {call();return as<Motion>(o)->human;};
}

Motion *motion_of(const char *name) {
    auto *m=new Motion;
    m->name.assign(name,name+std::string_view(name).size());
    return m;
}
Thing *actor{};
void open_scene() {
    sceneRoot=things.emplace_back(new Thing);
    auto *other=build("camera");
    other->name=u"Cameras";
    actor=build("actor");
    actor->name=u"SK_actor_female(Clone)";
    actor->at={5,1,2};
    actor->parts[AnimatorPart][0]->value=2;
    // One part of the actor is off to begin with.
    part(actor,RendererPart)->on=false;
    sceneRoot->children={other,actor};
}
void close_scene() {
    destroy(sceneRoot);
    sceneRoot=actor=nullptr;
}
bool untouched(const Thing *a) {
    const auto &r=a->parts[RendererPart];
    return r[0]->on && r[1]->on && !r[2]->on && a->parts[AnimatorPart][0]->value==2;
}
std::vector<Thing *> copies() {
    std::vector<Thing *> out;
    for (auto *t:things) if (t->copy && t->native) out.push_back(t);
    return out;
}

int run() {
    Live live;
    Understudy u;
    connect_fake(live,u);
    std::vector<std::string> notes;
    u.note=[&](std::string line) {notes.push_back(std::move(line));};
    for (const char *who:{"chr_a","chr_b","chr_case","chr_plain"}) {
        exist.insert(stand_ins::path_of(std::string(who)+"_postmodel"));
        exist.insert(std::string("assets/beyond/dynamicassets/gameplay/prefabs/uimodels/")+who+"_uimodel.prefab");
    }
    auto *idle=motion_of("A_actor_a_idle_loop"),*special=motion_of("A_actor_a_idle_sp_01");
    special->loops=false;
    worldMotions["chr_a"]={motion_of("A_actor_a_run_loop"),nullptr,special,idle};
    worldMotions["chr_b"]={motion_of("A_actor_b_idle_loop")};
    worldMotions["Chr_Case"]={motion_of("A_actor_c_idle_loop")};

    explain=[&] {
        std::cerr<<"phase "<<int(u.facts.phase)<<" problem \""<<u.facts.problem<<"\" motion "<<u.facts.motion<<" failures "<<u.counts.failures<<'\n';
        for (size_t i=notes.size()>6?notes.size()-6:0;i<notes.size();++i) std::cerr<<"  "<<notes[i]<<'\n';
    };
    Settings settings;
    uint64_t revision=0;
    double now=100;
    bool asked{},darkness{},tpose{};
    // Whoever is in the scene is seen, and nobody in the built pose.
    const auto watch=[&] {
        int shown=0;
        for (auto *c:copies()) if (lit(c)) {
            ++shown;
            tpose|=std::abs(bone(c,"Bip001_L_Hand")->at.y-1.4f)<.01f;
        }
        if (actor) darkness|=int(lit(actor))+shown!=1;
        else darkness|=shown!=0;
    };
    const auto step=[&](int times=1) {
        while (times--) {
            u.tick(live,settings,revision,now+=.016,std::exchange(asked,false));
            watch();
        }
    };
    const auto choose=[&](const char *character,const char *motion="",bool on=true) {
        settings={true,on,true,character,motion};
        ++revision;
    };
    const auto opened=[&] {return std::count_if(files.begin(),files.end(),[](const File &f) {return f.open;});};
    const auto playing=[&] {return std::count_if(stages.begin(),stages.end(),[](const Stage &s) {return s.valid;});};
    // Nothing is left behind, a few frames after the end at the latest.
    const auto clean=[&] {return copies().empty() && !playing() && !opened() && fake::handles().empty() && u.idle();};
    const auto phase=[&] {return u.facts.phase;};
    using enum Understudy::Phase;

    // Without a wish nothing happens, and without a scene nothing is held.
    open_scene();
    step(40);
    CHECK(clean() && untouched(actor));
    choose("CHR_A_postmodel");
    close_scene();
    step(40);
    CHECK(clean() && phase()==Away);

    // The scene opens before the game has read its tables.
    open_scene();
    step(40);
    CHECK(phase()==Waiting && untouched(actor) && u.choice.characters.empty());
    gameState=20;
    step(10);
    CHECK(phase()==Waiting && !opened());
    tablesRead=true;
    autoDone=false;
    step(200);
    CHECK(phase()==Loading && opened()==2 && untouched(actor) && copies().empty());
    CHECK(u.choice.characters==(std::vector<std::string>{"Chr_Case","chr_a","chr_b"}));
    for (auto &f:files) f.done=true;
    step(3);
    CHECK(phase()==Trying && untouched(actor)==false && lit(actor) && copies().size()==1 && !lit(copies()[0]));
    step(10);
    autoDone=true;
    CHECK(phase()==Shown && u.facts.character=="chr_a" && u.facts.motion=="A_actor_a_idle_loop" && u.facts.automatic && !darkness);
    CHECK(u.choice.motionsOf=="chr_a" && u.choice.motions==(std::vector<std::string>{"A_actor_a_idle_loop","A_actor_a_idle_sp_01","A_actor_a_run_loop"}));
    auto *copy=copies()[0];
    // It stands at the feet of the actor, as part of the scene, with the
    // layer and the finest level, and nothing of it acts on its own.
    CHECK(copy->parent==sceneRoot && std::abs(copy->at.x-5)<.01f && std::abs(copy->at.y-1)<.01f && std::abs(copy->at.z-2)<.01f);
    CHECK(copy->parts[RendererPart][0]->value==11 && !copy->parts[GroupPart][0]->value && !copy->parts[ColliderPart][0]->on);
    CHECK(!copy->parts[AnimatorPart][0]->events && !copy->parts[AnimatorPart][0]->value && !copy->parts[AnimatorPart][0]->controller);
    CHECK(!lit(actor) && !actor->parts[AnimatorPart][0]->value && playing()==1);
    // The actor walks off with the camera and turns, and the game switches
    // one of its parts on again.
    actor->at={8,1,4};
    actor->parts[RendererPart][1]->on=actor->parts[RendererPart][2]->on=true;
    u.tick(live,settings,revision,now+=.016);
    CHECK(copy->at.x<5.5f && !actor->parts[RendererPart][1]->on);
    for (int i=0;i<200;++i) u.tick(live,settings,revision,now+=.016);
    CHECK(std::abs(copy->at.x-8)<.05f && std::abs(copy->at.z-4)<.05f && !lit(actor));
    actor->parts[RendererPart][2]->on=false;

    // Read again without a change, who stands there stays.
    choose("CHR_A_postmodel");
    step(5);
    CHECK(phase()==Shown && copies().size()==1 && copies()[0]==copy);
    // Another one comes, with a motion of its own choice.
    choose("chr_case");
    step();
    CHECK(copies().empty() && lit(actor) && actor->parts[AnimatorPart][0]->value==2);
    step(30);
    CHECK(phase()==Shown && u.facts.character=="Chr_Case" && !darkness);
    choose("chr_a","a_ACTOR_a_idle_SP_01");
    step(30);
    CHECK(phase()==Shown && u.facts.motion=="A_actor_a_idle_sp_01" && !u.facts.automatic);
    // A motion that ends starts over.
    stages.back().time=3.9;
    step();
    CHECK(stages.back().time>3);
    stages.back().time=4.01;
    step();
    CHECK(stages.back().time==0);
    // The game takes the scene away.
    close_scene();
    step(8);
    CHECK(phase()==Away && clean());

    // The account has chosen nobody, and the scene is there before its actor.
    open_scene();
    auto *late=sceneRoot->children.back();
    sceneRoot->children.pop_back();
    actor=nullptr;
    step(40);
    CHECK(phase()==Waiting && copies().empty());
    step(700);
    CHECK(u.facts.problem=="no administrator on this title screen");
    late->name=u"sk_Actor_no_gender";
    sceneRoot->children.push_back(late);
    actor=late;
    step(60);
    CHECK(phase()==Shown && u.facts.problem.empty() && !darkness);
    // The game exchanges the actor, then the model goes without the scene.
    actor=build("actor");
    actor->name=u"SK_actor_male";
    part(actor,RendererPart)->on=false;
    actor->parts[AnimatorPart][0]->value=2;
    sceneRoot->children.push_back(actor);
    destroy(late);
    darkness=false;
    u.tick(live,settings,revision,now+=.016);
    CHECK(untouched(actor) && copies().empty());
    step(40);
    CHECK(phase()==Shown && !lit(actor) && !darkness);
    destroy(copies()[0]);
    u.tick(live,settings,revision,now+=.016);
    CHECK(phase()==Kept && untouched(actor) && u.facts.problem=="the game removed the model");
    // F10 is the way to try once more.
    choose("chr_a");
    step(30);
    CHECK(phase()==Shown && !darkness);
    // Off, in the middle of it.
    choose("chr_a","",false);
    step(8);
    CHECK(clean() && untouched(actor) && phase()==Away);
    // On again while the scene is still there, without anybody chosen.
    choose("");
    step(40);
    CHECK(phase()==Kept && u.facts.problem.empty() && untouched(actor) && copies().empty());
    close_scene();
    step(8);
    CHECK(clean());

    // What cannot come leaves the administrator alone and says why.
    const auto stays=[&](const char *why) {
        step(90);
        const bool ok=phase()==Kept && u.facts.problem==why && untouched(actor) && copies().empty() && !playing();
        close_scene();
        step(8);
        return ok && clean();
    };
    open_scene();
    choose("chr_nobody");
    step(90);
    CHECK(phase()==Waiting && untouched(actor));
    now+=21;
    CHECK(stays("no such character"));
    // Back from the game the tables are known long before the files are open.
    const auto everything=std::exchange(exist,{});
    open_scene();
    choose("chr_a");
    step(90);
    CHECK(phase()==Waiting && !opened());
    exist=everything;
    step(40);
    CHECK(phase()==Shown && !darkness);
    close_scene();
    step(8);
    CHECK(clean());
    for (int fault=0;fault<5;++fault) {
        open_scene();
        choose("chr_b");
        autoDone=false;
        step(30);
        CHECK(phase()==Loading && opened()==2);
        // The model is asked for first, its motions second.
        auto &model=files[files.size()-3],&motions=files.back();
        CHECK(model.open && motions.open);
        const bool first=fault<3;
        if (fault%3==0) (first?model:motions).error=true;
        else if (fault%3==1) (first?model:motions).throws=true;
        else {
            motions.done=true;
            now+=130;
        }
        // Without its motions for the world there are those of the menu.
        menuMotions["chr_b"]={};
        if (!first) model.done=autoDone=true;
        CHECK(stays(!first?"no motions in its controller":fault==2?"load took too long":"load failed"));
        autoDone=true;
    }
    // A character without an entity uses the motions of its menu model.
    open_scene();
    choose("chr_plain");
    menuMotions["chr_plain"]={motion_of("A_actor_plain_idle")};
    step(40);
    CHECK(phase()==Shown && u.facts.motion=="A_actor_plain_idle" && u.repertoire.source==Repertoire::Menu && !darkness);
    close_scene();
    step(8);
    CHECK(clean());

    // Never in the built pose: what does not reach the bones, or stretches
    // the arms out, makes way for the next motion and in the end for the
    // administrator.
    auto *stiff=motion_of("A_actor_b_idle_loop"),*cross=motion_of("A_actor_b_greet");
    stiff->moves=false;
    cross->spread=true;
    worldMotions["chr_b"]={stiff,cross};
    menuMotions["chr_b"]={motion_of("A_actor_b_idle")};
    open_scene();
    choose("chr_b","A_actor_b_greet");
    step(90);
    CHECK(phase()==Trying && lit(actor));
    step(150);
    CHECK(phase()==Shown && u.repertoire.source==Repertoire::Menu && u.facts.motion=="A_actor_b_idle" && u.facts.automatic);
    choose("chr_b","no_such_motion");
    controllerMoves=true;
    step(90);
    CHECK(phase()==Shown && u.facts.motion.empty() && u.repertoire.source==Repertoire::World); // the controller's own
    CHECK(std::find(notes.begin(),notes.end(),"chr_b has no motion no_such_motion")!=notes.end());
    controllerMoves=false;
    menuMotions["chr_b"]={stiff};
    choose("chr_b");
    step(200);
    CHECK(stays("none of its motions moves the model") && !tpose && !darkness);
    worldMotions["chr_b"]={motion_of("A_actor_b_idle_loop")};

    // A tool asks for the motions of somebody else while the world is on.
    gameState=40;
    choose("chr_b");
    step(20);
    CHECK(!opened() && u.choice.motionsOf!="chr_a");
    choose("chr_a");
    asked=true;
    step(10);
    CHECK(u.choice.motionsOf=="chr_a" && u.choice.motions.size()==3 && clean() && phase()==Away);
    const auto reads=u.repertoire.loads;
    asked=true;
    step(10);
    CHECK(u.repertoire.loads==reads);
    choose("chr_nobody");
    asked=true;
    step(10);
    CHECK(u.choice.motionsOf=="chr_nobody" && u.choice.motions.empty() && clean());
    gameState=20;

    // Away, off and somebody else, after every number of frames, again and
    // again. 80 frames are well past the first appearance.
    for (int end=0;end<3;++end) for (int frames=0;frames<80;frames+=1+frames/30) for (const bool slow:{false,true}) {
        open_scene();
        choose("chr_a");
        autoDone=!slow;
        step(frames);
        if (slow && frames%2) files.back().done=true;
        step(2);
        autoDone=true;
        if (end==0) close_scene();
        else choose(end==1?"chr_a":"chr_b","",end!=1);
        step(1);
        if (end==0) CHECK(copies().empty());
        else CHECK(lit(actor) || phase()==Shown);
        step(40);
        if (end==1) CHECK(untouched(actor) && clean());
        if (end==2) CHECK(phase()==Shown && u.facts.character=="chr_b" && copies().size()==1);
        if (end) close_scene();
        step(8);
        CHECK(clean() && !darkness && !tpose);
    }

    // Any single call may throw. Either the administrator is seen or the
    // other one, never both or nobody, and it can be tried again.
    const auto before=u.counts.failures+u.troupe.counts.failures;
    int reached=0;
    for (int n=0;n<2000;++n) {
        open_scene();
        choose("chr_a");
        faultIn=n;
        darkness=false;
        step(60);
        // A motion that failed gives way to the others, one second each.
        for (int i=0;i<500 && phase()!=Shown && phase()!=Kept;++i) step();
        const bool fired=faultIn<0;
        reached+=fired;
        if (!(phase()==Shown || (phase()==Kept && !u.facts.problem.empty())) || darkness || tpose) {
            std::cerr<<"fault "<<n<<" phase "<<int(phase())<<" dark "<<darkness<<" problem "<<u.facts.problem<<"\n";
            return 1;
        }
        faultIn=-1;
        choose("chr_b");
        step(40);
        CHECK(phase()==Shown && u.facts.character=="chr_b");
        // And while everything goes back.
        faultIn=n%40;
        choose("chr_b","",false);
        step(2);
        faultIn=-1;
        step(8);
        CHECK(lit(actor));
        close_scene();
        step(8);
        if (!clean()) {
            std::cerr<<"fault "<<n<<" left copies="<<copies().size()<<" files="<<opened()<<" handles="<<fake::handles().size()<<"\n";
            return 1;
        }
        if (!fired && n>200) break;
    }
    CHECK(reached>300 && u.counts.failures+u.troupe.counts.failures>before);
    std::cout<<"reached "<<reached<<" calls, "<<u.counts.shown<<" appearances\n";
    return 0;
}
}
// The module around it, as far as it gets without a game.
int settings() {
    namespace fs=std::filesystem;
    const auto root=fs::absolute("understudy-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root);
    const auto write=[&](const char *text) {std::ofstream(root/"efmr-login.ini")<<text;};
    std::ostringstream log;
    const auto line=[&] {log.str({});login::report(log);return log.str();};
    login::configure(root,log);
    write("[login]\nenabled=off\ncharacter=chr_a\n");
    login::configure(root,log);
    CHECK(login::status().state=="off" && login::status().wanted.empty() && log.str().empty() && line().empty());
    write("[login]\ncharacter=chr_a\nmotion=go\n");
    login::configure(root,log);
    CHECK(login::status().state=="connecting" && login::status().wanted=="chr_a" && login::status().wantedMotion=="go");
    CHECK(line().starts_with("Title screen connecting character=chr_a characters=0 ") && line().empty());
    write("[login]\ncharacter\n");
    login::configure(root,log);
    CHECK(log.str()=="Title screen settings unrecognised, keeping previous selection\n" && login::status().wanted=="chr_a");
    fs::remove(root/"efmr-login.ini");
    login::configure(root,log);
    CHECK(login::status().state=="off" && line().starts_with("Title screen off character=none "));
    return 0;
}
int main() {
    if (run() || settings()) return 1;
    std::cout<<"understudy checks passed\n";
}
