#include "fake_engine.h"
#include "game/effects.cpp"
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
using namespace ef::effects;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
// A Transform that is its own GameObject.
struct Node : fake::Object {
    std::vector<Node *> children;
    bool active=true;
    Node *add(std::u16string text) {
        auto *n=new Node;
        n->name=std::move(text);
        children.push_back(n);
        return n;
    }
};
Node *node(void *o) {return static_cast<Node *>(static_cast<fake::Object *>(o));}
void *object(Node *n) {return static_cast<fake::Object *>(n);}
// The game's pool hands the same object out again under another number.
struct Instance {
    uint32_t uid{};
    bool pooled{},valid=true;
    int32_t loading{};
    std::string name;
    void *bone{};
    camera::Vec3 offset{};
    bool rotation{};
    int finished{};
};
Instance pool;
uint32_t nextUid=10;
unsigned made;
std::vector<Node *> squadModels,displays;
int squad,managerObject;
Node *leading{};
bool squadLoading,noInstance,throwing;
std::vector<std::u16string *> strings;

void connect_fake(Module &s) {
    fake::bind(s.unity);
    static void *player[2]{nullptr,&squad};
    s.unity.string_new=[](const char *text)->Object {
        strings.push_back(new std::u16string(text,text+std::strlen(text)));
        return strings.back();
    };
    s.fields.field_static_get_value=[](Object,void *out) {*static_cast<void **>(out)=&managerObject;};
    s.scene.api=&s.unity;
    s.scene.cachedPtr=fake::cachedPtr;
    s.squad.squad=sizeof(void *);
    s.menus=true;
    s.displays.searched=true;
    s.squad.player.fn=[](const void *)->Object {return player;};
    s.squad.loading.fn=[](Object,const void *) {return squadLoading;};
    s.squad.count.fn=[](Object,const void *) {return int32_t(squadModels.size());};
    s.squad.member.fn=[](Object,int32_t i,const void *)->Object {return object(squadModels[size_t(i)]);};
    s.squad.model.fn=s.model.fn=s.scene.gameObject.fn=s.objectTransform.fn=s.scene.transform.fn=
        [](Object o,const void *)->Object {return o;};
    s.leader.fn=[](const void *)->Object {return leading?object(leading):nullptr;};
    s.scene.name.fn=[](Object o,const void *)->Object {return &node(o)->name;};
    s.scene.activeInHierarchy.fn=[](Object o,const void *) {return node(o)->active;};
    s.childCount.fn=[](Object o,const void *) {return int32_t(node(o)->children.size());};
    s.child.fn=[](Object o,int32_t i,const void *)->Object {return object(node(o)->children[size_t(i)]);};
    s.api.create.fn=[](Object manager,Object name,Object bone,bool rotation,camera::Vec3 offset,Object scale,Object clock,const void *)->Reference {
        if (throwing) throw 1;
        if (manager!=&managerObject || scale || clock || noInstance) return {};
        const auto &text=*static_cast<std::u16string *>(name);
        pool={++nextUid,false,true,0,{},bone,offset,rotation};
        for (const auto c:text) pool.name+=char(c);
        ++made;
        return {&pool,pool.uid};
    };
    s.api.uid.fn=[](Object o,const void *) {return static_cast<Instance *>(o)->uid;};
    s.api.pooled.fn=[](Object o,const void *) {return static_cast<Instance *>(o)->pooled;};
    s.api.valid.fn=[](Object o,const void *) {return static_cast<Instance *>(o)->valid;};
    s.api.loading.fn=[](Object o,const void *) {return static_cast<Instance *>(o)->loading;};
    s.api.finish.fn=[](Object o,bool force,bool graceful,const void *) {
        // As the game ends an effect that is no longer wanted.
        if (!force && graceful) ++static_cast<Instance *>(o)->finished;
        static_cast<Instance *>(o)->pooled=true;
    };
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
}
void rules(Module &s,std::vector<EngineEffect> r) {
    s.publishedRules=std::move(r);
    s.publishedValues.assign(s.publishedRules.size(),{});
    ++s.publishedLayout;
    ++s.revision;
}
void value(Module &s,size_t i,bool active,float y=0) {
    s.publishedValues[i]={active,{0,y,0}};
    ++s.revision;
}
// A frame in which every pause has passed.
void frame(Module &s) {
    s.nextLook=0;
    for (auto &h:s.held) h.next=0;
    effects::tick(nullptr,0);
}

int lifetime() {
    auto &s=mod();
    connect_fake(s);
    const auto character=[](std::u16string name) {
        auto *model=new Node;
        model->name=std::move(name);
        auto *root=model->add(u"Root");
        root->add(u"Bip001")->add(u"Bip001 Head");
        root->add(u"PropBone_01");
        return model;
    };
    auto *first=character(u"chr_0000_demo_postmodel(Clone)"),*second=character(u"chr_0001_other_postmodel(Clone)");
    auto *head=first->children[0]->children[0]->children[0];
    squadModels={first,second};
    leading=first;
    const EngineEffect halo{"a.efvk","nativeeffecthalo","P_demo_halo","CHR_0000_demo_postmodel","bip001_head"};
    EngineEffect trail{"a.efvk","nativeeffecttrail","P_demo_trail","",""};
    trail.rotation=false;
    rules(s,{halo});
    frame(s);
    frame(s);
    CHECK(!made && !s.models.size());

    value(s,0,true,.25f);
    frame(s);
    CHECK(made==1 && pool.name=="P_demo_halo" && pool.bone==object(head) && pool.offset.y==.25f && pool.rotation && s.playing==1);
    frame(s);
    CHECK(made==1);
    // Loading takes a few frames. Then the game runs it.
    pool.loading=1;
    frame(s);
    CHECK(made==1 && !pool.finished);
    // The script lets go: it ends as the game ends it, once.
    value(s,0,false);
    frame(s);
    frame(s);
    CHECK(pool.finished==1 && !s.held[0].instance && fake::handles().empty());

    // One that ran out by itself had its turn, until the next time.
    value(s,0,true);
    frame(s);
    CHECK(made==2);
    pool.pooled=true;
    frame(s);
    frame(s);
    CHECK(made==2 && !pool.finished);
    value(s,0,false);
    frame(s);
    value(s,0,true);
    frame(s);
    CHECK(made==3);
    // The object already serves another effect of the game. Hands off.
    pool.uid=++nextUid;
    value(s,0,false);
    frame(s);
    CHECK(!pool.finished && !pool.pooled);

    // A change of scene destroys effects. The next world gets a new one.
    auto lasting=halo;
    lasting.repeat=true;
    rules(s,{lasting});
    value(s,0,true);
    frame(s);
    CHECK(made==4);
    pool.loading=1;
    pool.valid=false;
    frame(s);
    frame(s);
    CHECK(made==5);
    // The character leaves the screen, or its bones are gone.
    squadModels={second};
    frame(s);
    frame(s);
    CHECK(pool.finished==1 && made==5 && !s.held[0].instance);
    squadModels={first,second};
    frame(s);
    CHECK(made==6);
    head->native=nullptr;
    frame(s);
    CHECK(pool.finished==1 && !s.held[0].instance);
    head->native=head;
    frame(s);
    CHECK(made==7);
    // A squad that is being put together names nobody for a moment.
    squadLoading=true;
    frame(s);
    CHECK(!pool.finished);
    squadLoading=false;
    // Hidden Mods, or a file without the section any more.
    value(s,0,false);
    frame(s);
    CHECK(pool.finished==1);
    value(s,0,true);
    frame(s);
    CHECK(made==8);
    // A reload ends it as well. The same section then starts a new one.
    const auto before=pool.uid;
    unsigned ended=unsigned(s.ended);
    rules(s,{lasting,trail});
    value(s,0,true);
    frame(s);
    CHECK(made==9 && s.ended==ended+1 && pool.uid!=before && !pool.finished && s.held[0].instance);
    rules(s,{});
    frame(s);
    CHECK(pool.finished==1 && fake::handles().empty());

    // Without a model it belongs to whoever is in control.
    trail.repeat=true;
    rules(s,{trail});
    value(s,0,true);
    frame(s);
    CHECK(made==10 && pool.bone==object(first) && !pool.rotation);
    leading=second;
    frame(s);
    CHECK(pool.finished==1);
    frame(s);
    CHECK(made==11 && pool.bone==object(second));
    // A menu character of another prefab is found as well.
    value(s,0,false);
    frame(s);
    auto *shown=character(u"chr_0000_demo_uimodel(Clone)");
    s.displays.list.push_back(s.unity.gchandle_new_weakref(object(shown),false));
    auto menu=halo;
    menu.model="chr_0000_demo_uimodel";
    rules(s,{menu});
    s.displays.list.push_back(s.unity.gchandle_new_weakref(object(shown),false));
    value(s,0,true);
    s.displays.searched=true;
    frame(s);
    // Reset with the rules: the list fills from OnAwake or one search.
    display_awake(object(shown));
    s.displays.searched=true;
    frame(s);
    CHECK(made==12 && pool.bone==object(shown->children[0]->children[0]->children[0]));
    shown->active=false;
    frame(s);
    CHECK(pool.finished==1);

    // A name that the game does not know is tried once, not every frame.
    squadModels={first};
    rules(s,{lasting});
    value(s,0,true);
    frame(s);
    CHECK(made==13);
    pool.loading=2;
    frame(s);
    frame(s);
    frame(s);
    CHECK(made==13 && s.held[0].spent);
    noInstance=true;
    value(s,0,false);
    frame(s);
    value(s,0,true);
    frame(s);
    frame(s);
    CHECK(s.held[0].spent && !s.held[0].instance);
    noInstance=false;
    // Exceptions of the game stay inside, and end the module in time.
    value(s,0,false);
    frame(s);
    throwing=true;
    value(s,0,true);
    for (int i=0;i<40;++i) frame(s);
    CHECK(s.broken && s.failures==failureLimit);
    return 0;
}

int scripts() {
    namespace fs=std::filesystem;
    const auto mods=fs::absolute("engine-effect-case/Mods"),dir=mods/"Local";
    fs::create_directories(dir);
    Scripts vm;
    auto load=[&](std::string_view data,std::string_view features="engine-effects") {
        std::ofstream(dir/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=look.ini\n";
        std::ofstream(dir/"look.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    load("[NativeEffectA]\neffect=P_a\nactive=1\n","engine-nodes");
    CHECK(vm.stats().fallbackPacks==1 && vm.engine().effects.empty());
    for (const auto bad:{"effect=P_a","active=1","effect=..\\mine\nactive=1","effect=Assets/P_a\nactive=1","effect=P a\nactive=1","effect=P_a.prefab\nactive=1",
             "effect=P_a\nactive=1\noffset=1,2","effect=P_a\nactive=1\nrepeat=1","effect=P_a\nactive=1\nbone=a/b","effect=P_a\nactive=1\nactive=0",
             "effect=P_a\nactive=1\nscale=2"}) {
        load(std::string("[NativeEffectBad]\n")+bad+"\n");
        CHECK(vm.stats().fallbackPacks==1 && vm.engine().effects.empty());
    }
    load(R"([NativeEffectA]
effect=P_Demo_01
model=Chr_Demo
bone=Bip001 Head
active=window_width > 1
offset=0,window_width/10,40
rotate=off
repeat=on
)");
    CHECK(!vm.stats().fallbackPacks && vm.engine().effects.size()==1);
    const auto &e=vm.engine().effects[0];
    CHECK(e.effect=="P_Demo_01" && e.model=="Chr_Demo" && e.bone=="Bip001 Head" && !e.rotation && e.repeat);
    vm.present({.time=1,.width=1});
    CHECK(!vm.engine().effectValues[0].active && !vm.engine().effectRevision);
    vm.present({.time=2,.width=2});
    CHECK(vm.engine().effectValues[0]==EngineEffectValue({true,{0,.2f,10}}) && vm.engine().effectRevision==1);
    vm.present({.time=3,.width=2});
    CHECK(vm.engine().effectRevision==1);
    return 0;
}
}

int main() {
    for (const auto test:{lifetime,scripts}) if (const auto line=test()) return line;
    std::cout<<"Engine effects: lifetime and scripts\n";
    return 0;
}
