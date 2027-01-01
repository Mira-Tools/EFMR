// Runs the dance module itself against a few fake characters: who comes, where
// they stand, what their hands hold, and that nothing of them stays behind.
#include "baked_file.h"
#include "fake_engine.h"
#include "game/bone_rules.cpp"
#include "game/dance.cpp"
#include <iostream>
#include <map>

using namespace ef;
using namespace ef::dance;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
// A Transform that is its own GameObject and, at the top, its own Animator.
struct Node : fake::Object {
    Node *up{};
    std::vector<Node *> children;
    Transform local;
    bool active=true;
    bool copy{},destroyed{};
    int file{};
    Node *add(std::u16string text,Vec3 at) {
        auto *n=new Node;
        n->name=std::move(text);
        n->up=this;
        n->local.position=at-world().position;
        children.push_back(n);
        return n;
    }
    Transform world() const {
        if (!up) return local;
        const auto p=up->world();
        return {p.position+camera::rotate(p.rotation,local.position),camera::normalize(p.rotation*local.rotation)};
    }
    Node *find(std::u16string_view text) {
        if (name==text) return this;
        for (auto *c:children) if (auto *n=c->find(text)) return n;
        return nullptr;
    }
    // What an animator does in every frame.
    void animate(const Node &from) {
        if (up) local=from.local;
        for (size_t i=0;i<children.size();++i) children[i]->animate(*from.children[i]);
    }
    void kill() {native=nullptr;for (auto *c:children) c->kill();}
};
struct Entity : fake::Object {void *animator{};bool released{};};
struct Array {void *header[3]{};size_t count{};};
Node *node(void *o) {return static_cast<Node *>(static_cast<fake::Object *>(o));}
void *object(Node *n) {return static_cast<fake::Object *>(n);}
Entity *entity(void *o) {return static_cast<Entity *>(static_cast<fake::Object *>(o));}

// `tall` stretches the whole body.
Node *character(std::u16string name,float tall=1) {
    auto *top=new Node;
    top->name=std::move(name);
    auto *base=top->add(u"Bip001",Vec3{0,.9f,0}*tall),*pelvis=base->add(u"Bip001_Pelvis",Vec3{0,.9f,0}*tall);
    auto *spine=pelvis->add(u"Bip001_Spine",Vec3{0,1,0}*tall),*chest=spine->add(u"Bip001_Spine1",Vec3{0,1.15f,0}*tall);
    chest->add(u"Bip001_Neck",Vec3{0,1.35f,0}*tall)->add(u"Bip001_Head",Vec3{0,1.42f,0}*tall);
    for (const bool left:{true,false}) {
        const float s=left?-1.f:1.f;
        const std::u16string g=left?u"Bip001_L_":u"Bip001_R_";
        auto *collar=chest->add(g+u"Clavicle",Vec3{.03f*s,1.33f,0}*tall);
        // Not a bone of the body: the game's animator leaves it alone.
        collar->add(g+u"Pad",Vec3{.1f*s,1.36f,0}*tall);
        auto *fore=collar->add(g+u"UpperArm",Vec3{.13f*s,1.32f,0}*tall)->add(g+u"Forearm",Vec3{.36f*s,1.32f,-.01f}*tall);
        fore->add(g+u"Hand",Vec3{.58f*s,1.32f,0}*tall);
        pelvis->add(g+u"Thigh",Vec3{.09f*s,.86f,0}*tall)->add(g+u"Calf",Vec3{.09f*s,.42f,.01f}*tall)->add(g+u"Foot",Vec3{.09f*s,.08f,-.02f}*tall);
    }
    return top;
}
Node *clone(const Node *n,Node *up=nullptr) {
    auto *c=new Node(*n);
    c->native=c;
    c->up=up;
    for (auto &child:c->children) child=clone(child,c);
    return c;
}

Entity leader,mate;
std::vector<Entity *> squad;
std::vector<Node *> copies;
std::map<int,bool> files;
bool loaded=true,loading{},throwing{};
Node *prefab;
int statics[4],game[4];
Array none;
std::u16string text;

}
// The private calls of the engine, answered by the objects above.
struct ef::actor::Fake {static void connect(Engine &a) {
    static void *player[2]{nullptr,&squad};
    a.squad=sizeof(void *);
    a.animatorAt=offsetof(Entity,animator);
    a.player.fn=[](const void *)->Object {return player;};
    a.mainCharacter.fn=[](const void *)->Object {return static_cast<fake::Object *>(&leader);};
    a.squadLoading.fn=[](Object,const void *) {return false;};
    a.slotCount.fn=[](Object,const void *) {return int32_t(squad.size());};
    a.member.fn=[](Object,int32_t i,const void *)->Object {return static_cast<fake::Object *>(squad[size_t(i)]);};
    a.released.fn=[](Object o,const void *) {return entity(o)->released;};
    a.active.fn=[](Object o,const void *) {return node(o)->active;};
    a.animation.fn=a.transform.fn=a.gameObject.fn=[](Object o,const void *)->Object {return o;};
    a.componentIn.fn=[](Object o,Object,bool,const void *)->Object {return o;};
    a.componentsIn.fn=[](Object,Object,bool,const void *)->Object {return &none;};
    a.name.fn=[](Object o,const void *)->Object {return &node(o)->name;};
    a.parent.fn=[](Object o,const void *)->Object {return node(o)->up?object(node(o)->up):nullptr;};
    a.childCount.fn=[](Object o,const void *) {return int32_t(node(o)->children.size());};
    a.child.fn=[](Object o,int32_t i,const void *)->Object {return object(node(o)->children[size_t(i)]);};
    a.getPose.fn=[](Object o,Vec3 *p,camera::Quat *q,const void *) {const auto t=node(o)->world();*p=t.position;*q=t.rotation;};
    a.getLocal.fn=[](Object o,Vec3 *p,camera::Quat *q,const void *) {*p=node(o)->local.position;*q=node(o)->local.rotation;};
    a.setLocal.fn=[](Object o,Vec3 p,camera::Quat q,const void *) {if (throwing) throw 1;node(o)->local={p,q};};
    a.scale.fn=[](Object,float *v,const void *) {v[0]=v[1]=v[2]=1;};
}};
struct ef::state::Fake {static void connect(Reader &r) {
    // The loader of the world says whether it is being changed.
    r.instance.fn=[](const void *)->Object {return game;};
    r.world=0;
    std::memset(game,1,sizeof game);
    r.isLoading.fn=[](Object,const void *) {return loading;};
    r.loader=statics;
}};
// A floor at the height of the characters with a step two metres ahead.
struct ef::ground::Fake {static void connect(Reader &r) {
    r.cast.fn=[](Vec3 from,Vec3 way,Reader::Hit *hit,float most,int32_t,int32_t triggers,const void *) {
        hit->point={from.x,from.x>11.5f?5.5f:5,from.z};
        hit->normal={0,1,0};
        return way.y==-1 && triggers==1 && from.y>hit->point.y && from.y-hit->point.y<most;
    };
    r.mask=statics;
}};
namespace {
void connect_fake(Module &s) {
    fake::bind(s.game.api);
    s.game.keep=s.game.api.gchandle_new_weakref;
    s.game.cachedPtr=fake::cachedPtr;
    s.game.api.string_new=[](const char *c)->void * {const std::string t(c);text.assign(t.begin(),t.end());return &text;};
    s.game.fields.field_static_get_value=[](void *,void *out) {void *p=&statics;std::memcpy(out,&p,sizeof p);};
    actor::Fake::connect(s.actors);
    state::Fake::connect(s.scenes);
    ground::Fake::connect(s.grounds);

    auto &c=s.troupe.calls;
    c.exists.fn=[](Object path,uint8_t,const void *) {return static_cast<std::u16string *>(path)->find(u"chr_guest")!=std::u16string::npos;};
    c.hash.fn=[](Object,const void *) {return asset::PathHash{1};};
    c.load.fn=[](asset::PathHash,Object,uint8_t,const void *) {
        asset::Handle h{};
        h.assetProxy=int(files.size())+1;
        files[h.assetProxy]=true;
        return h;
    };
    c.done.fn=[](asset::Handle *,const void *) {return loaded;};
    c.failed.fn=[](asset::Handle *,const void *) {return false;};
    c.get.fn=[](asset::Handle *,const void *)->Object {
        return object(prefab);
    };
    c.dispose.fn=[](asset::Handle *h,const void *) {files[h->assetProxy]=false;};
    c.copy.fn=[](Object prefab,Vec3,camera::Quat,const void *)->Object {
        auto *n=clone(node(prefab));
        n->name+=u"(Clone)";
        n->copy=true;
        copies.push_back(n);
        return object(n);
    };
    c.destroy.fn=[](Object o,const void *) {node(o)->destroyed=true;node(o)->kill();};
    c.setActive.fn=[](Object o,bool on,const void *) {node(o)->active=on;};
    c.componentsIn.fn=[](Object o,Object type,bool,const void *)->Object {
        static struct {Array head;void *item;} one;
        one.head.count=type?1:0;
        one.item=o;
        return &one;
    };
    c.transform.fn=c.gameObject.fn=[](Object o,const void *)->Object {return o;};
    c.setPose.fn=[](Object o,Vec3 p,camera::Quat q,const void *) {node(o)->local={p,q};};
    c.enable.fn=c.enableCollider.fn=[](Object,bool,const void *) {};
    c.setController.fn=[](Object,Object,const void *) {};
    c.setCulling.fn=[](Object,int32_t,const void *) {};
    static int animator;
    c.animatorType=&animator;
    s.frameCount.fn=[](const void *) {static int32_t n;return ++n;};
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
}
std::shared_ptr<motion::Performance> performance(size_t parts=1) {
    auto show=std::make_shared<motion::Performance>();
    show->skeleton=motion::standard_skeleton();
    show->length=100;
    show->set.name="Test";
    for (size_t i=0;i<parts;++i) {
        auto vmd=std::make_unique<motion::Vmd>();
        // The second part of a formation begins beside the middle.
        vmd->bones["\xe3\x82\xbb\xe3\x83\xb3\xe3\x82\xbf\xe3\x83\xbc"].keys.push_back({0,{float(i)*10,-1,0},{0,0,0,1},{}});
        vmd->last=3000;
        motion::Performance::Dancer d;
        d.motion=std::move(vmd);
        show->dancers.push_back(std::move(d));
        auto &last=show->dancers.back();
        last.solver=std::make_unique<const motion::Solver>(show->skeleton,*last.motion);
    }
    return show;
}

// A converted dance for two builds, which lowers the hips by another amount
// for each. It moves the hips and the upper arms and nothing in between.
std::shared_ptr<motion::Performance> converted() {
    BakedFile file;
    file.head(2,0);
    for (const bool tall:{false,true}) {
        file.body(tall?.9f:0,tall?.977f:.7815f,100,0,2,3,0);
        file.name("Bip001_Pelvis").put(uint8_t(2)).turn({0,0,0,1});
        for (int i=0;i<2;++i) file.put(Vec3{0,tall?-.2f:-.05f,0});
        file.still("Bip001_L_UpperArm",{},camera::euler(0,0,30)).still("Bip001_R_UpperArm",{},camera::euler(0,0,-30));
    }
    auto show=std::make_shared<motion::Performance>();
    show->skeleton=motion::standard_skeleton();
    show->length=100;
    show->set.name="Converted";
    motion::Performance::Dancer d;
    d.baked=std::make_unique<const motion::Baked>(motion::parse_baked(std::move(file.bytes)));
    show->dancers.push_back(std::move(d));
    return show;
}

int rules_checks(Module &s,Node *first,Node *second,const std::function<void(int)> &tick,
                 const std::function<void(std::shared_ptr<const motion::Performance>)> &order) {
    auto &r=ef::rules::mod();
    r.game=s.game;
    actor::Fake::connect(r.actors);
    ef::rules::connect(r);
    r.link.mainThread=GetCurrentThreadId();
    r.link.state=engine::Link::Ready;
    ef::rules::used=true;
    const auto pad=[](Node *n) {return n->find(u"Bip001_R_Pad")->local.rotation;};
    const auto turned=[](camera::Quat q) {return 2*std::acos(std::min(1.f,std::abs(q.w)))*180/camera::pi;};
    const auto frame=[&](int times=1) {while (times--) {tick(1);r.nextScan=0;ef::rules::tick(&r,.1f);}};
    motion::BoneRule arm;
    arm.source="Bip001_R_UpperArm";
    arm.target="Bip001_R_Pad";
    arm.measure=motion::BoneRule::Swing;
    arm.axis=arm.turn={0,0,1};
    arm.curve={{-90,-45},{90,45}};
    auto collar=arm;
    collar.target="Bip001_R_Clavicle";
    collar.turn={0,1,0};
    collar.curve={{-180,10}};
    for (const auto &rule:{arm,collar}) r.publishedRules.push_back({"a.efvk","nativebonerule","chr_lead_postmodel",rule});
    r.publishedOrder={0,1};
    r.publishedValues={{1,true},{1,false}};
    ++r.publishedLayout;
    ++r.revision;

    // Outside a dance the pad follows the arm of the one model it is for.
    auto *upper=first->find(u"Bip001_R_UpperArm");
    // Without a mesh the pose that is found first is the bind pose.
    frame(2);
    upper->local.rotation=camera::euler(0,0,-40);
    frame(2);
    CHECK(std::abs(turned(pad(first))-20)<.05f && turned(pad(second))<.01f && r.models.size()==2);
    upper->local.rotation={0,0,0,1};
    frame();
    CHECK(turned(pad(first))<.05f);

    // During a dance the arm hangs lower, as the motion has it. A hand on its
    // anchor stays there although another rule turns its shoulder first.
    auto show=performance();
    motion::Contact c;
    c.bone="Bip001_Pelvis";
    c.offset={.25f,.1f,.15f};
    c.in=0;
    show->set.contacts={c};
    r.publishedValues[1].active=true;
    ++r.revision;
    order(show);
    frame(4);
    const auto hand=first->find(u"Bip001_R_Hand")->world().position;
    const auto hip=first->find(u"Bip001_Pelvis")->world();
    const auto way=hand-hip.position-camera::rotate(hip.rotation,c.offset);
    CHECK(s.show && s.dancers[0].ruled && s.grips.size()==1 && camera::dot(way,way)<1e-5f);
    const float low=turned(pad(first));
    CHECK(low>10 && low<40 && r.models[0].lent);
    // The rule is switched off and on while it goes on.
    r.publishedValues[0].active=false;
    ++r.revision;
    frame(2);
    CHECK(turned(pad(first))<.01f);
    r.publishedValues[0].active=true;
    ++r.revision;
    frame(2);
    CHECK(std::abs(turned(pad(first))-low)<.05f);
    // After it the game's pose counts again, for both.
    stop();
    frame(2);
    CHECK(!s.show && !r.models[0].lent && turned(pad(first))<.05f && std::abs(turned(first->find(u"Bip001_R_Clavicle")->local.rotation)-10)<.05f);
    // A rule and a hand on its anchor can turn the same bone, also one that
    // a converted dance leaves to the game. Neither adds to itself.
    auto elbow=arm;
    elbow.target="Bip001_R_Forearm";
    elbow.curve={{-180,10}};
    r.publishedRules={{"a.efvk","nativebonerule","chr_lead_postmodel",elbow}};
    r.publishedOrder={0};
    r.publishedValues={{1,true}};
    ++r.publishedLayout;
    ++r.revision;
    frame(2);
    auto *forearm=first->find(u"Bip001_R_Forearm");
    CHECK(std::abs(turned(forearm->local.rotation)-10)<.05f);
    show=converted();
    show->set.contacts={c};
    order(show);
    frame(4);
    const auto bent=forearm->local.rotation;
    CHECK(s.show && s.dancers[0].baked && s.dancers[0].ruled && s.grips.size()==1 && turned(bent)>15);
    frame(40);
    CHECK(camera::same_rotation(forearm->local.rotation,bent));
    stop();
    frame(2);
    CHECK(!s.show && std::abs(turned(forearm->local.rotation)-10)<.05f);
    // Nothing is left when the rules go.
    r.publishedRules.clear();
    r.publishedOrder.clear();
    r.publishedValues.clear();
    ++r.publishedLayout;
    ++r.revision;
    frame(2);
    CHECK(r.models.empty() && fake::handles().empty() && turned(first->find(u"Bip001_R_Clavicle")->local.rotation)<.01f);
    return 0;
}

// The cursor of a camera that looks along -X at the leader, who faces it.
Node *view;
Vec3 cursor;

// The same stage, contacts and stand-ins for a dance without a motion to fit.
int conversions(Module &s,Node *first,const std::function<void(int)> &tick,const std::function<void(std::shared_ptr<const motion::Performance>)> &order) {
    const auto at=[](Node *n,std::u16string_view bone) {return n->find(bone)->world().position;};
    const auto length=[](Vec3 v) {return std::sqrt(camera::dot(v,v));};
    // The game leans the spine, which the file leaves to it.
    auto *spine=first->find(u"Bip001_Spine");
    spine->local.rotation=camera::euler(12,5,0);
    const auto pelvis=at(first,u"Bip001_Pelvis"),hand=at(first,u"Bip001_R_Hand");
    auto show=converted();
    show->set.characters[1]="chr_guest";
    motion::Contact c;
    c.dancer=2;
    c.left=true;
    c.other=1;
    c.bone="Bip001_R_Hand";
    show->set.contacts={c};
    loaded=true;
    prefab=character(u"chr_guest_postmodel",1.25f);
    place(2,{-.5f,0,.1f,0});
    s.notes.clear();
    order(show);
    tick(12);
    CHECK(s.show && s.dancers.size()==2 && s.dancers[0].baked && !s.dancers[0].map && s.dancers[1].baked && s.dancers[1].standIn>=0);
    // Each has the build for its own legs.
    auto *guest=copies.back();
    CHECK(length(at(first,u"Bip001_Pelvis")-pelvis-Vec3{0,-.05f,0})<1e-3f && std::abs(at(guest,u"Bip001_Pelvis").y-(5+.9f*1.25f-.2f))<1e-3f);
    const auto said=[&](std::string_view text) {return std::any_of(s.notes.begin(),s.notes.end(),[&](const auto &n) {return n.find(text)!=n.npos;});};
    CHECK(said("converted body=1/2") && said("converted body=2/2"));
    // The hands meet, although the way to one of them leads over a bone that
    // the game moves.
    CHECK(s.grips.size()==1 && s.outOfReach<1e-3f && length(at(guest,u"Bip001_L_Hand")-at(first,u"Bip001_R_Hand"))<2e-3f);
    CHECK(length(at(first,u"Bip001_R_Hand")-hand)>.1f && camera::same_rotation(spine->local.rotation,camera::euler(12,5,0)));
    // The stage counts once: two metres ahead, one to the right, on the step.
    place(0,{1,0,2,90});
    tick(6);
    const auto there=at(first,u"Bip001_Pelvis");
    CHECK(length(there-Vec3{12,5.5f+.85f,19})<1e-3f && first->local.position.x==10);
    const auto beside=at(guest,u"Bip001_Pelvis")-there;
    CHECK(std::abs(std::hypot(beside.x,beside.z)-std::hypot(.7f,.1f))<1e-3f && length(at(guest,u"Bip001_L_Hand")-at(first,u"Bip001_R_Hand"))<2e-3f);
    place(0,{});
    place(2,{});
    tick(6);
    // The mouse takes a hand of it as well.
    const auto before=at(first,u"Bip001_R_Hand");
    cursor=before;
    drag(s,true,true);
    CHECK(s.grab.number==1 && s.grab.part==motion::Puppet::RightHand);
    cursor=before+Vec3{0,.1f,.05f};
    for (int i=0;i<10;++i) {drag(s,true,false);tick(1);}
    CHECK(length(at(first,u"Bip001_R_Hand")-before-Vec3{0,.1f,.05f})<.01f);
    drag(s,false,false);
    stop();
    tick(8);
    CHECK(!s.show && length(at(first,u"Bip001_Pelvis")-pelvis)<1e-4f && length(at(first,u"Bip001_R_Hand")-hand)<1e-4f);
    CHECK(s.troupe.empty() && fake::handles().empty() && guest->destroyed);
    return 0;
}

int drags(Module &s,Node *first,const std::function<void(int)> &tick,const std::function<void(std::shared_ptr<const motion::Performance>)> &order) {
    view=new Node;
    view->local={{20,0,0},camera::euler(0,-90,0)};
    s.camera.fn=[](const void *)->Object {return object(view);};
    s.cursor.fn=[](const void *) {return cursor;};
    s.cursorRay.fn=[](Object,Vec3 at,const void *) {return motion::Ray{{20,at.y,at.z},{-1,0,0}};};
    const auto hand=[&] {return first->find(u"Bip001_R_Hand")->world().position;};
    const auto away=[&](Vec3 a,Vec3 b) {return std::sqrt(camera::dot(a-b,a-b));};
    order(performance());
    tick(3);
    const auto place=hand();
    cursor=place;
    drag(s,true,true);
    CHECK(s.grab.number==1 && s.grab.part==motion::Puppet::RightHand && std::abs(s.grab.at.x-place.x-.1f)<.02f);
    // The hand follows in the plane of the picture, wherever the camera goes.
    cursor=place+Vec3{0,.1f,.15f};
    for (int i=0;i<10;++i) {drag(s,true,false);tick(1);}
    CHECK(away(hand(),place+Vec3{0,.1f,.15f})<.01f && away(first->find(u"Bip001_R_Foot")->world().position,{10-.02f,5.08f,19.91f})<.02f);
    // It swings back to the motion, and nothing of it is left in the end.
    drag(s,false,false);
    tick(1);
    CHECK(s.dancers[0].puppet->moving() && !s.grab.number);
    tick(40);
    CHECK(!s.dancers[0].puppet->moving() && away(hand(),place)<1e-3f);
    // Beside everyone nothing is taken.
    cursor={0,9,9};
    drag(s,true,true);
    CHECK(!s.grab.number);
    drag(s,true,false);
    cursor=place;
    drag(s,true,true);
    stop();
    tick(2);
    CHECK(!s.show && !s.grab.number && away(first->find(u"Bip001_Pelvis")->world().position,{10,5.9f,20})<1e-3f);
    drag(s,true,false);
    drag(s,false,false);
    return 0;
}

int run() {
    auto &s=mod();
    connect_fake(s);
    prefab=character(u"chr_guest_postmodel");
    auto *first=character(u"chr_lead_postmodel(Clone)"),*second=character(u"chr_mate_postmodel(Clone)");
    first->local={{10,5,20},camera::euler(0,90,0)};
    second->local={{14,5,20},camera::euler(0,10,0)};
    leader.animator=object(first);
    mate.animator=object(second);
    squad={&leader,&mate};
    const auto at=[](Node *n,std::u16string_view bone) {return n->find(bone)->world().position;};
    const auto length=[](Vec3 v) {return std::sqrt(camera::dot(v,v));};
    const auto tick=[&](int times=1) {
        while (times--) {
            s.last-=int64_t(1e6); // frames of 0.1 s of a clock with 10 MHz
            dance::tick(&s,.1f);
        }
    };
    const auto order=[&](std::shared_ptr<const motion::Performance> show) {
        std::lock_guard lock(s.guard);
        s.order.start=std::move(show);
        s.status.phase=Status::Loading;
    };
    const auto open=[] {return std::count_if(files.begin(),files.end(),[](const auto &f) {return f.second;});};
    const auto alive=[] {return std::count_if(copies.begin(),copies.end(),[](const Node *n) {return !n->destroyed && n->native;});};
    const auto clean=[&] {return !alive() && !open() && s.dancers.empty() && !s.waiting.show && s.troupe.empty() && fake::handles().empty();};
    const auto rest=clone(first);
    const auto pelvis=at(first,u"Bip001_Pelvis");

    // A solo without guests touches nobody else and brings nothing in.
    s.active.skirt=false;
    s.published=s.active;
    s.active.fade=0;
    order(performance());
    tick(2);
    CHECK(s.show && s.dancers.size()==1 && copies.empty() && at(first,u"Bip001_Pelvis").y<pelvis.y-.04f);
    CHECK(at(second,u"Bip001_Pelvis").y==5.9f && status().cast.size()==1 && status().cast[0].name=="chr_lead_postmodel");

    const float height=at(first,u"Bip001_Pelvis").y;
    // The stage moves the picture, not the character, and the end brings the
    // picture back.
    CHECK(place(0,{1,0,2,90}) && !place(0,{6,0,0,0}) && !place(9,{}));
    tick(5);
    const auto there=at(first,u"Bip001_Pelvis");
    // The leader faces +X: two forward and one to the right.
    CHECK(std::abs(there.x-12)<.02f && std::abs(there.z-19)<.02f && first->local.position.x==10);
    // There it stands on the step, unless it is told not to.
    CHECK(std::abs(there.y-height-.5f)<1e-3f);
    s.active.ground=false;
    tick(5);
    CHECK(std::abs(at(first,u"Bip001_Pelvis").y-height)<1e-3f);
    s.active.ground=true;
    stop();
    tick(3);
    CHECK(!s.show && length(at(first,u"Bip001_Pelvis")-pelvis)<1e-4f && clean());
    for (const auto *bone:{u"Bip001_L_Hand",u"Bip001_R_Foot",u"Bip001_Head"}) CHECK(length(at(first,bone)-at(rest,bone))<1e-4f);
    place(0,{});

    // Someone from outside joins: first the files, then one hidden copy, then
    // everyone starts together.
    auto show=performance();
    show->set.characters[1]="chr_guest";
    show->set.characters[2]="chr_mate";
    show->set.characters[3]="chr_nobody";
    motion::Contact c;
    c.name="palms";
    c.dancer=2;
    c.left=true;
    c.other=1;
    c.bone="Bip001_R_Hand";
    show->set.contacts={c};
    c.name="lost";
    c.other=5;
    show->set.contacts.push_back(c);
    loaded=false;
    order(show);
    tick(3);
    CHECK(!s.show && s.waiting.show && open()==1 && !alive() && status().phase==Status::Loading);
    loaded=true;
    place(2,{-.5f,0,.1f,0});
    tick();
    CHECK(s.show && alive()==1 && copies[0]->active && s.dancers.size()==3 && !s.waiting.show && status().phase==Status::Playing);
    const auto cast=status().cast;
    CHECK(cast[1].number==2 && cast[1].standIn && cast[1].name=="chr_guest_postmodel" && cast[2].number==3 && !cast[2].standIn);
    auto *guest=copies[0];
    // 1.2 m to the right of the leader, half a metre back by its own place.
    CHECK(std::abs(guest->local.position.z-(20-.7f))<1e-3f && std::abs(at(guest,u"Bip001_Pelvis").z-19.3f)<.02f);
    CHECK(at(second,u"Bip001_Pelvis").x==14 && at(second,u"Bip001_Pelvis").y<5.9f-.04f);
    // Its hand fades in to that of the leader.
    tick(5);
    CHECK(length(at(guest,u"Bip001_L_Hand")-at(first,u"Bip001_R_Hand"))<2e-3f && s.grips.size()==1 && s.outOfReach<1e-3f);
    // Further away the arm points there without getting longer.
    place(2,{});
    tick(5);
    const float arm=length(at(guest,u"Bip001_L_Hand")-at(guest,u"Bip001_L_UpperArm"));
    CHECK(s.outOfReach>.1f && arm<.451f && arm>.44f);

    // Stop: the copy goes at once, its file some frames later.
    stop();
    tick();
    CHECK(!s.show && !alive() && open()==1);
    tick(6);
    CHECK(clean() && length(at(second,u"Bip001_Pelvis")-Vec3{14,5.9f,20})<1e-4f);

    // Two of one kind in a formation: the roots keep their distance, the
    // bodies dance where the motion has them.
    auto pair=performance(2);
    pair->set.characters[1]=pair->set.characters[2]="chr_guest";
    order(pair);
    tick(4);
    CHECK(s.show && alive()==2 && s.dancers.size()==3);
    const auto *one=copies[1],*two=copies[2];
    CHECK(length(one->local.position-two->local.position)>1.7f);
    CHECK(length(at(copies[1],u"Bip001_Pelvis")-at(first,u"Bip001_Pelvis"))>.6f);

    // New settings reach it while it goes on, guests included.
    s.published.fade=0;
    s.published.volume=.25f;
    s.revision.fetch_add(1);
    tick();
    CHECK(s.show && alive()==2 && s.active.volume==.25f);
    // The list can change as well. Indices that mean the same stay valid.
    {
        std::lock_guard lock(s.guard);
        const auto named=[](std::initializer_list<const char *> ids) {
            std::vector<motion::Set> sets;
            for (const auto *id:ids) sets.emplace_back().id=id;
            return sets;
        };
        s.scanned=true;
        replace(s,named({"b","c"}));
        s.status.current=1;
        const auto known=s.generation;
        replace(s,named({"b","c"}));
        CHECK(s.generation==known && s.status.current==1);
        replace(s,named({"a","b","c"}));
        CHECK(s.generation==known+1 && s.status.current==2);
        replace(s,named({"a"}));
        CHECK(s.status.current==-1);
        replace(s,{});
    }
    // A reload, a change of the scene, another performance, a failing game:
    // whatever ends it leaves nothing.
    s.scripts.fetch_add(1);
    tick();
    CHECK(!s.show && !alive());
    tick(6);
    CHECK(clean());
    for (int way=0;way<6;++way) {
        loaded=way!=0 && way!=5;
        order(pair);
        tick(4);
        CHECK((way!=0 && way!=5)==(s.show!=nullptr));
        if (way<2) loading=true;                 // while it waits, and while it plays
        else if (way==2) {for (auto *n:copies) if (!n->destroyed) n->kill();loading=true;}
        else if (way==3) throwing=true;
        else if (way==4) leader.released=true;
        else stop();
        tick();
        CHECK(!s.show && !s.waiting.show && !alive());
        loading=throwing=leader.released=false;
        // The game can stop ticking its world here. Its other frames do.
        for (int i=0;i<6;++i) dance::tick(nullptr,0);
        CHECK(clean() && status().phase==Status::Idle);
    }
    place(2,{});
    // The failing game above could not take its pose back.
    first->animate(*rest);
    if (const int line=rules_checks(s,first,second,[&](int n) {tick(n);},order)) return line;
    first->animate(*rest);
    if (const int line=drags(s,first,[&](int n) {tick(n);},order)) return line;
    first->animate(*rest);
    if (const int line=conversions(s,first,[&](int n) {tick(n);},order)) return line;
    first->animate(*rest);
    // One performance after another.
    loaded=true;
    order(pair);
    tick(4);
    order(performance());
    tick();
    CHECK(s.show && !alive() && s.dancers.size()==1);
    tick(6);
    stop();
    tick();
    CHECK(clean());
    CHECK(s.brought[1].load()==s.brought[2].load() && s.brought[0].load()==s.brought[3].load());
    return 0;
}
}
int main() {
    const int line=run();
    if (!line) std::cout<<"dance cast checks passed\n";
    return line;
}
