#include "fake_engine.h"
#include "game/model_nodes.cpp"
#include <cmath>
#include <iostream>

using namespace ef;
using namespace ef::nodes;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
// A Transform that is its own GameObject.
struct Node : fake::Object {
    Node *up{};
    std::vector<Node *> children;
    LocalPose pose;
    bool active=true;
    Node *add(std::u16string text) {
        auto *n=new Node;
        n->name=std::move(text);
        n->move(this);
        return n;
    }
    void move(Node *to) {
        if (up) std::erase(up->children,this);
        up=to;
        if (to) to->children.push_back(this);
    }
};
Node *node(void *o) {return static_cast<Node *>(static_cast<fake::Object *>(o));}
void *object(Node *n) {return static_cast<fake::Object *>(n);}
std::vector<Node *> squadModels,displays;
int squad;
bool squadLoading;
unsigned names,writes;

void connect_fake(Fx &s) {
    fake::bind(s.api);
    static void *player[2]{nullptr,&squad};
    s.scene.api=&s.api;
    s.scene.cachedPtr=fake::cachedPtr;
    s.squad.squad=sizeof(void *);
    s.menus=true;
    s.squad.player.fn=[](const void *)->Object {return player;};
    s.squad.loading.fn=[](Object,const void *) {return squadLoading;};
    s.squad.count.fn=[](Object,const void *) {return int32_t(squadModels.size());};
    s.squad.member.fn=[](Object,int32_t i,const void *)->Object {return object(squadModels[size_t(i)]);};
    s.squad.model.fn=s.model.fn=s.scene.gameObject.fn=s.objectTransform.fn=s.scene.transform.fn=
        [](Object o,const void *)->Object {return o;};
    s.scene.name.fn=[](Object o,const void *)->Object {++names;return &node(o)->name;};
    s.parent.fn=[](Object o,const void *)->Object {return node(o)->up?object(node(o)->up):nullptr;};
    s.activeSelf.fn=s.scene.activeInHierarchy.fn=[](Object o,const void *) {return node(o)->active;};
    s.childCount.fn=[](Object o,const void *) {return int32_t(node(o)->children.size());};
    s.child.fn=[](Object o,int32_t i,const void *)->Object {return object(node(o)->children[size_t(i)]);};
    s.read.fn=[](Object o,Vec3 *p,Quat *q,const void *) {*p=node(o)->pose.position;*q=node(o)->pose.rotation;};
    s.write.fn=[](Object o,Vec3 p,Quat q,const void *) {++writes;node(o)->pose={p,q};};
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
}
void rules(Fx &s,std::vector<EngineNode> r) {
    s.publishedRules=std::move(r);
    s.publishedValues.assign(s.publishedRules.size(),{});
    ++s.publishedLayout;
}
void value(Fx &s,size_t i,float y,bool active=true) {
    s.publishedValues[i].offset={0,y,0};
    s.publishedValues[i].active=active;
    ++s.revision;
}
void frame(Fx &s,bool scan=false) {
    if (scan) s.nextScan=0;
    nodes::tick(nullptr,0);
}
bool at(const Node *n,float y) {return std::abs(n->pose.position.y-y)<1e-5f;}

int run() {
    auto &s=fx();
    connect_fake(s);
    auto *model=new Node;
    model->name=u"chr_0000_demo_postmodel(Clone)";
    auto *root=model->add(u"Root");
    auto *body=root->add(u"Bip001");
    auto *hand=root->add(u"PropBone_Root")->add(u"PropBone_01"),*back=root->add(u"PropBone_02");
    auto *weapon=hand->add(u"wpn_demo(Clone)");
    root->add(u"Twin");root->add(u"Twin");
    squadModels={model};

    // Without an active rule nothing is looked up.
    rules(s,{{"a.efvk","nativenodeweapon","CHR_0000_demo_postmodel","Root/PropBone_Root/PropBone_01","wpn_demo",true},
             {"a.efvk","nativenoderoot","chr_0000_demo_postmodel","Root/Bip001","",false},
             {"a.efvk","nativenodelate","chr_0000_demo_postmodel","Root/Bip001","",false},
             {"a.efvk","nativenodetwin","chr_0000_demo_postmodel","Root/Twin","",false}});
    value(s,0,.1f,false);
    frame(s);
    CHECK(!names && !writes && s.models.empty());

    value(s,0,.1f);
    value(s,1,.05f);
    body->pose.position.y=1;
    frame(s);
    CHECK(at(weapon,.1f) && at(body,1.05f) && writes==2 && s.models.size()==1);
    // An idle prop costs no write and no name. An animated root does.
    const auto before=names;
    for (float y=2;y<5;++y) {
        body->pose.position.y=y;
        frame(s);
        CHECK(at(body,y+.05f) && at(weapon,.1f));
    }
    CHECK(writes==5 && names==before);

    // The second rule for the same node waits for the first one.
    value(s,2,.15f);
    frame(s);
    CHECK(at(body,4.05f));
    value(s,1,0,false);
    frame(s);
    CHECK(at(body,4.15f));
    value(s,2,0,false);
    frame(s);
    CHECK(at(body,4));

    // The game hangs the weapon on the back and gives it its pose there.
    weapon->move(back);
    weapon->pose={{7,7,7}};
    frame(s);
    CHECK(at(weapon,7) && s.held.empty());
    weapon->move(hand);
    weapon->pose={};
    frame(s);
    CHECK(at(weapon,.1f));
    // Another weapon on the same anchor is not the one of the rule, and is
    // asked for its name only once.
    auto *other=hand->add(u"wpn_other(Clone)");
    weapon->active=false;
    frame(s);
    CHECK(at(other,0) && at(weapon,0));
    const auto asked=names;
    frame(s);frame(s);
    CHECK(names==asked);
    weapon->active=true;
    frame(s);
    CHECK(at(weapon,.1f) && at(other,0));

    // A reload keeps the original of a node that stays under a rule.
    rules(s,{{"b.efvk","nativenodeweapon","chr_0000_demo_postmodel","Root/PropBone_Root/PropBone_01","",true}});
    other->active=false;
    value(s,0,.3f);
    frame(s);
    CHECK(at(weapon,.3f));
    // Two active children without a name are ambiguous.
    other->active=true;
    hand->add(u"third")->active=false;
    frame(s);
    CHECK(at(weapon,0) && at(other,0));
    other->active=false;
    frame(s);
    CHECK(at(weapon,.3f));

    // Members keep their models while the squad loads, and lose the shift
    // when they leave it.
    squadLoading=true;
    frame(s,true);
    CHECK(at(weapon,.3f));
    squadLoading=false;
    squadModels.clear();
    frame(s,true);
    CHECK(at(weapon,0) && s.models.empty() && s.held.empty());

    // A character of a menu, below a container.
    auto *display=new Node;
    display->name=u"CharacterSlot";
    model->move(display);
    display_awake(object(display));
    frame(s,true);
    CHECK(at(weapon,.3f) && s.models.size()==1);
    // Destroyed objects are dropped without a call on them.
    for (auto *n:{display,model,root,hand,weapon}) n->native=nullptr;
    const auto total=writes;
    frame(s,true);
    CHECK(s.models.empty() && s.held.empty() && s.displays.list.empty() && writes==total && fake::handles().empty());

    // A game that keeps throwing ends the module, not the frame.
    squadModels={model};
    model->native=model;
    s.squad.player.fn=[](const void *)->Object {throw 1;};
    for (unsigned i=0;i<failureLimit+5;++i) frame(s,true);
    CHECK(s.broken && s.failures==failureLimit);
    return 0;
}
}

int main() {return run();}
