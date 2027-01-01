#include "fake_engine.h"
#include "uid/layers.cpp"
#include <iostream>
#include <sstream>

using namespace ef;
using namespace ef::layers;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
// A GameObject that is its own Transform and Canvas.
struct Group : fake::Object {float opacity=1;};
struct Node : fake::Object {
    Node *up{};
    std::vector<Node *> children;
    Group *group{};
    bool active=true,canvas{};
    int order{},mode=1;
    Node *add(std::u16string text) {
        auto *n=new Node;
        n->name=std::move(text);
        n->up=this;
        children.push_back(n);
        return n;
    }
};
Node *node(void *o) {return static_cast<Node *>(static_cast<fake::Object *>(o));}
Group *group(void *o) {return static_cast<Group *>(static_cast<fake::Object *>(o));}
void *object(Node *n) {return static_cast<fake::Object *>(n);}
std::vector<Node *> canvases;
unsigned added,destroyed,searches,writes;
bool refuse;

void connect(Module &s) {
    fake::bind(s.game.api);
    s.game.cachedPtr=fake::cachedPtr;
    s.classType=s.typeObject=[](Object o)->Object {return o;};
    s.findAll.fn=[](Object,int32_t,const void *)->Object {
        ++searches;
        if (refuse) throw 1;
        return &canvases;
    };
    s.length.fn=[](Object,const void *) {return int32_t(canvases.size());};
    s.valueAt.fn=[](Object,int32_t i,const void *)->Object {return object(canvases[size_t(i)]);};
    s.isRoot.fn=[](Object o,const void *) {
        for (auto *n=node(o)->up;n;n=n->up) if (n->canvas) return false;
        return true;
    };
    s.activeSelf.fn=[](Object o,const void *) {return node(o)->active;};
    s.order.fn=[](Object o,const void *) {return int32_t(node(o)->order);};
    s.mode.fn=[](Object o,const void *) {return int32_t(node(o)->mode);};
    s.name.fn=[](Object o,const void *)->Object {return &node(o)->name;};
    s.gameObject.fn=s.transform.fn=[](Object o,const void *)->Object {return o;};
    s.parent.fn=[](Object o,const void *)->Object {return node(o)->up?object(node(o)->up):nullptr;};
    s.childCount.fn=[](Object o,const void *) {return int32_t(node(o)->children.size());};
    s.child.fn=[](Object o,int32_t i,const void *)->Object {return object(node(o)->children[size_t(i)]);};
    s.component.fn=[](Object o,Object,const void *)->Object {return static_cast<fake::Object *>(node(o)->group);};
    s.addComponent.fn=[](Object o,Object,const void *)->Object {
        ++added;
        return static_cast<fake::Object *>(node(o)->group=new Group);
    };
    s.opacity.fn=[](Object o,const void *) {return group(o)->opacity;};
    s.setOpacity.fn=[](Object o,float v,const void *) {++writes;group(o)->opacity=v;};
    s.destroy.fn=[](Object o,const void *) {++destroyed;group(o)->native=nullptr;};
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
    s.link.wanted=true;
}
std::string names(const Listing &l) {
    std::string out;
    for (const auto &layer:l.layers) {
        if (layer.parent) out+='-';
        out+=layer.name+(layer.canvas?"*":"")+(layer.world?"w":"")+(layer.hidden?"!":"")+' ';
    }
    return out;
}

int run() {
    auto &s=mod();
    // Before the first request nothing connects or runs.
    layers::on_frame();
    std::ostringstream log;
    report(log);
    CHECK(s.link.state==engine::Link::Idle && log.str().empty() && answered(0));
    show_all();
    CHECK(!s.busy && ask()==0 && s.link.state==engine::Link::Pending && listing().state==Listing::Connecting);
    connect(s);

    auto *hud=new Node,*plates=new Node,*top=new Node;
    hud->name=u"Hud";hud->canvas=true;hud->order=10;
    auto *map=hud->add(u"MiniMap"),*bars=hud->add(u"\u8840\u6761"),*quest=hud->add(u"Quest"),*closed=hud->add(u"Closed");
    quest->canvas=true;quest->order=12;
    auto *deep=bars->add(u"Row")->add(u"Deep");
    deep->canvas=true;
    closed->active=false;
    bars->group=new Group;
    bars->group->opacity=.8f;
    plates->name=u"Plates";plates->canvas=true;plates->mode=2;
    top->name=u"Top";top->canvas=true;top->order=99;
    canvases={plates,hud,quest,deep,top};
    auto refresh=[&] {
        const auto n=ask();
        layers::run(nullptr,0);
        return n && answered(n)?listing():Listing{};
    };
    auto l=refresh();
    CHECK(names(l)=="Top* Hud* -MiniMap -\xe8\xa1\x80\xe6\x9d\xa1 -Quest* -Deep* Plates*w " && l.complete && searches==1);
    // Without a request or a hidden layer a frame costs one load.
    CHECK(!s.busy);
    layers::run(nullptr,0);
    CHECK(searches==1 && !writes);
    const auto id=[&](std::string_view name) {
        for (const auto &layer:listing().layers) if (layer.name==name) return layer.id;
        return 0u;
    };
    const uint32_t both[]={id("MiniMap"),id("\xe8\xa1\x80\xe6\x9d\xa1")},unknown[]={id("Top"),9999};
    CHECK(!set(unknown,true) && !s.busy && set(both,true));
    layers::run(nullptr,0);
    CHECK(added==1 && map->group->opacity==gone && bars->group->opacity==gone && !top->group && s.hiddenCount==2);
    layers::run(nullptr,0);
    CHECK(writes==2 && s.busy);
    // Numbers stay with their object.
    l=refresh();
    CHECK(id("MiniMap")==both[0] && names(l).find("-MiniMap! ")!=std::string::npos);
    // The game fades its group meanwhile. That value comes back later.
    bars->group->opacity=0;
    layers::run(nullptr,0);
    CHECK(bars->group->opacity==gone);
    // Hiding twice keeps what was there.
    CHECK(set(both,true));
    layers::run(nullptr,0);
    CHECK(set(std::span(both).subspan(1),false));
    layers::run(nullptr,0);
    CHECK(bars->group->opacity==0 && bars->group->native && !destroyed && map->group->opacity==gone);
    // The runtime's own component goes away with the layer's return.
    CHECK(set(std::span(both).first(1),false));
    layers::run(nullptr,0);
    CHECK(destroyed==1 && map->group->opacity==1 && !s.busy && s.held.empty());

    // A page that is built anew is another layer. The old one is forgotten.
    map->group=nullptr;
    const uint32_t quests[]={id("Quest")};
    CHECK(set(quests,true));
    layers::run(nullptr,0);
    quest->native=nullptr;
    quest->group->native=nullptr;
    layers::run(nullptr,0);
    CHECK(s.held.empty() && s.hiddenCount==0);
    canvases={hud,top};
    hud->children={map,bars};
    map->name=u"Map2";
    l=refresh();
    CHECK(names(l)=="Top* Hud* -Map2 -\xe8\xa1\x80\xe6\x9d\xa1 " && !set(quests,true));
    const uint32_t some[]={id("Top"),id("Map2")};
    CHECK(set(some,true));
    layers::run(nullptr,0);
    CHECK(s.held.size()==2);
    show_all();
    layers::run(nullptr,0);
    CHECK(s.held.empty() && top->group->opacity==1 && map->group->opacity==1);
    report(log);
    CHECK(log.str()=="Interface layers active listed=4 lists=3 hidden=0 failures=0\n");

    // Another thread never touches the game, and failures end the module.
    s.link.mainThread=0;
    const auto waiting=ask();
    layers::run(nullptr,0);
    CHECK(!answered(waiting));
    s.link.mainThread=GetCurrentThreadId();
    refuse=true;
    for (unsigned i=0;i<failureLimit;++i) layers::run(nullptr,0);
    CHECK(s.broken && ask()==0 && listing().state==Listing::Unavailable);
    return 0;
}
}

int main() {return run();}
