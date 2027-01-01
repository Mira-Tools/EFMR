// Runs the dash module itself beside a small game that dashes, sprints,
// spends and regains its energy and takes its props away. The module must
// keep the picture and must not change anything that the game goes by.
#include "fake_engine.h"
#include "game/dash.cpp"
#include <cstddef>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>

using namespace ef;
using namespace ef::dash;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
using motion::Quat;
using motion::Vec3;
constexpr float frameTime=1/60.f;
// A Transform that is its own GameObject and, at the top, its own Animator.
struct Node : fake::Object {
    Node *up{};
    std::vector<Node *> children;
    Transform local;
    bool active=true,copied{};
    int writes{};
    Node *add(std::u16string text,Vec3 at={}) {
        auto *n=new Node;
        n->name=std::move(text);
        n->up=this;
        n->local.position=at;
        children.push_back(n);
        return n;
    }
    Node *find(std::u16string_view text) {
        if (name==text) return this;
        for (auto *c:children) if (auto *n=c->find(text)) return n;
        return nullptr;
    }
    void kill() {
        native=nullptr;
        for (auto *c:std::exchange(children,{})) c->kill();
        if (up) std::erase(up->children,this);
        up=nullptr;
    }
};
Node *node(void *o) {return static_cast<Node *>(static_cast<fake::Object *>(o));}
void *object(Node *n) {return static_cast<fake::Object *>(n);}

// Managed objects that are only read by their fields.
struct Managed {const void *klass{};void *monitor{};};
struct Array {Managed head;void *bounds{};size_t count{};std::byte items[1];};
template<class T> void *array_of(const std::vector<T> &v) {
    auto *memory=static_cast<std::byte *>(std::calloc(1,0x20+sizeof(T)*(v.size()+1)));
    const size_t n=v.size();
    std::memcpy(memory+0x18,&n,sizeof n);
    for (size_t i=0;i<n;++i) std::memcpy(memory+0x20+i*sizeof(T),&v[i],sizeof(T));
    return memory;
}
struct List {Managed head;void *items{};int32_t size{};};
struct Dictionary {Managed head;void *entries{};int32_t count{};};
template<class V> struct Slot {int32_t hash,next,key,unused;V value;};
List *list_of(std::vector<void *> v) {return new List{{},array_of(v),int32_t(v.size())};}
template<class V> Dictionary *dictionary_of(const std::vector<std::pair<int,V>> &v) {
    std::vector<Slot<V>> slots;
    for (const auto &[key,value]:v) {
        // A free entry lies before each one.
        slots.push_back({-1,0,key,0,{}});
        slots.push_back({key,0,key,0,value});
    }
    return new Dictionary{{},array_of(slots),int32_t(slots.size())};
}
int classes[8];
enum Class {EffectStep,PropStep,MotionStep,PartStep,SoundStep,StrangeStep};
struct Step {
    Managed head;
    bool devOnly{},event{},shown=true,material{},all{};
    float delay{};
    int32_t index{},holder{};
};
Step *step(Class kind,int index,float delay,bool shown=true,bool material=false) {
    auto *s=new Step;
    s->head.klass=&classes[kind];
    s->index=index;
    s->delay=delay;
    s->shown=shown;
    s->material=material;
    return s;
}
struct File {Managed head;int64_t hash{};};
struct Script {Managed head;void *none{},*steps{},*files{};};
struct PropRecord {Managed head;void *object{};bool visible{};};
struct Effect {
    Managed head;
    uint32_t uid{};
    bool pooled{},recycled{},turns{},loops{},shows=true;
    int32_t loading=1;
    std::u16string *name{};
    void *body{},*target{},*scale{};
    Vec3 offset{};
    float left{};
};
struct Order {Managed head;int32_t reason{};};
struct Show {Managed head;Script *script{};void *props{},*effects{},*commands{};bool leaving{},playing{};};
struct Gait {Managed head;bool pressed{},stick{};};
struct Mover {Managed head;Gait *gait{};int32_t mode=1;bool moving{};};
struct Skills {Managed head;void *timer{};bool skill{},stunned{},attacked{};};
struct Extra {Managed head;bool special{};int32_t kind{};void *config{};};
struct Config {Managed head;void *dashes{};};
struct Animation {Managed head;void *animator{};void *request{};Extra *extra{};std::array<bool,3> montage{};};
struct Entity {Managed head;Animation *animation{};Mover *mover{};Skills *skills{};bool released{},alive=true;};
struct Player {Managed head;float energy=3,since=9;bool exhausted{},sprinting{};};
Entity *entity(void *o) {return static_cast<Entity *>(o);}

constexpr int32_t dashLeft=101,dashRight=102,plainDash=103,sprint=105,strange=106;

// The character of the game with its own rules.
struct Game {
    std::u16string name=u"chr_0013_aglina_postmodel";
    Node *root{},*model{};
    Entity who;
    Player player;
    std::vector<Effect *> living;
    std::set<Node *> copies;
    std::map<int,bool> files;
    std::map<int,std::pair<int,bool>> requests; // parts of the model by request
    int request{},uids{},created{};
    Show *show{};
    PropRecord prop;
    Node *propParent{};
    Effect *effects[2]{};
    // The animator.
    StateInfo now{},next{};
    float length=3.4667f,blend{};
    Vec3 place{};
    float clock{};
    bool mounted{},tinted{},loading{},menu{};
    std::vector<void *> script;
    Game() {
        root=new Node;
        root->name=u"Entity";
        model=root->add(name);
        auto *base=model->add(u"Bip001",{0,.9f,0}),*pelvis=base->add(u"Bip001 Pelvis"),*spine=pelvis->add(u"Bip001 Spine",{0,.1f,0});
        auto *chest=spine->add(u"Bip001 Spine1",{0,.2f,0}),*neck=chest->add(u"Bip001 Neck",{0,.25f,0}),*head=neck->add(u"Bip001 Head",{0,.1f,0});
        head->add(u"eye_L",{.03f,.05f,.1f});
        for (const bool left:{true,false}) {
            const float s=left?-1.f:1.f;
            const std::u16string side=left?u"Bip001 L ":u"Bip001 R ";
            auto *hand=chest->add(side+u"Clavicle",{.05f*s,.2f,0})->add(side+u"UpperArm",{.1f*s,0,0})->add(side+u"Forearm",{.25f*s,0,0})->add(side+u"Hand",{.22f*s,0,0});
            if (!left) hand->add(u"WepR");
            pelvis->add(side+u"Thigh",{.1f*s,0,0})->add(side+u"Calf",{0,-.42f,0})->add(side+u"Foot",{0,-.4f,0});
        }
        chest->add(u"wing",{0,.1f,-.1f});   // moves in the dash only
        chest->add(u"buckle",{0,.1f,.1f});  // nobody moves it
        // What hangs on a bone already, and may go at any time.
        spine->add(u"P_sheath(Clone)");
        who.animation=new Animation;
        who.animation->animator=object(model);
        auto *dashes=new Config{{},list_of({model})};
        who.animation->extra=new Extra{{},true,0,dashes};
        who.mover=new Mover;
        who.mover->gait=new Gait;
        who.skills=new Skills;
        who.skills->timer=&who;
        script={step(PropStep,0,0),step(PropStep,0,2.4f,false),step(EffectStep,0,0),step(EffectStep,1,0),step(SoundStep,0,1)};
        now.name=sprint;
    }
    Vec3 tip(const char16_t *bone) {
        Transform t;
        std::vector<Node *> way;
        for (auto *n=model->find(bone);n && n!=model;n=n->up) way.insert(way.begin(),n);
        for (auto *n:way) t={t.position+camera::rotate(t.rotation,n->local.position),camera::normalize(t.rotation*n->local.rotation)};
        return t.position;
    }
    // The animator writes every bone it knows in every frame.
    static Transform clip(const std::u16string &bone,const Transform &rest,float t) {
        const float tau=2*camera::pi,sway=std::sin(t*tau/1.2f),landing=std::clamp((t-2.3f)*2,0.f,1.f),start=std::exp(-t*8);
        auto p=rest;
        if (bone==u"Bip001") p.position=p.position+Vec3{0,.35f*(1-landing)*(1-start)+.03f*sway,0};
        if (bone==u"Bip001 Spine") p.rotation=camera::euler(50*(1-landing)+3*sway,0,0);
        if (bone==u"Bip001 L Thigh" || bone==u"Bip001 R Thigh") p.rotation=camera::euler(30*(1-landing)+5*sway-40*start,0,0);
        if (bone==u"wing") p.rotation=camera::euler(0,0,60+10*sway);
        return p;
    }
    static Transform run(const std::u16string &bone,const Transform &rest,float t) {
        auto p=rest;
        const float s=std::sin(t*12);
        if (bone==u"Bip001") p.position=p.position+Vec3{0,.05f*std::abs(s),0};
        if (bone==u"Bip001 Spine") p.rotation=camera::euler(15,5*s,0);
        if (bone==u"Bip001 L Thigh") p.rotation=camera::euler(-45*s,0,0);
        if (bone==u"Bip001 R Thigh") p.rotation=camera::euler(45*s,0,0);
        return p;
    }
    std::map<Node *,Transform> rests;
    void animate(Node *n) {
        const bool bone=n->name.starts_with(u"Bip001") || n->name==u"wing" || n->name==u"eye_L";
        if (bone) {
            const auto &rest=rests.try_emplace(n,n->local).first->second;
            const auto pose=[&](const StateInfo &s) {
                return s.name==dashLeft || s.name==dashRight?clip(n->name,rest,s.time*s.length):run(n->name,rest,clock);
            };
            auto p=pose(now);
            if (next.name) {
                const auto q=pose(next);
                const float w=std::min(blend/.3f,1.f);
                p={p.position+(q.position-p.position)*w,camera::slerp(p.rotation,q.rotation,w)};
            }
            // The wing is in the clip of the dash alone.
            if (n->name!=u"wing" || now.name==dashLeft || now.name==dashRight) n->local=p;
        }
        for (auto *c:n->children) if (!c->copied) animate(c);
    }
    Effect *effect(const char16_t *what,Node *on,float lives) {
        auto *e=new Effect;
        e->uid=uint32_t(++uids);
        e->name=new std::u16string(what);
        e->target=object(on);
        e->body=object(new Node);
        e->left=lives;
        e->turns=true;
        living.push_back(e);
        return e;
    }
    bool has_energy() const {return !player.exhausted && player.energy>=1;}
    // The second dash in a row, as the special one.
    void dash(int32_t side=dashLeft) {
        if (!has_energy() && player.exhausted) return;
        player.energy=std::max(player.energy-1,0.f);
        player.since=0;
        if (player.energy<1e-4f) player.exhausted=true;
        finish();
        next={};
        next.name=side;
        next.length=length;
        blend=0;
        who.mover->mode=20;
        who.mover->moving=player.sprinting=who.mover->gait->pressed=true;
        show=new Show;
        show->playing=true;
        show->script=new Script;
        show->script->none=list_of({});
        show->script->steps=list_of(script);
        show->script->files=list_of({new File{{},77}});
        show->commands=list_of({});
        who.animation->request=show;
        propParent=(mounted?new Node:model->find(u"WepR"))->add(u"WepRParent",{.1f,0,0});
        auto *thing=propParent->add(u"wpn(Clone)");
        auto *blade=thing->add(u"blade",{0,.3f,0});
        prop={};
        prop.object=object(thing);
        prop.visible=true;
        auto *anchor=model->find(u"Bip001 Spine1")->add(u"P_gliderParent",{0,0,-.2f});
        effects[0]=effect(u"P_glider",anchor,2.7f);
        effects[1]=effect(u"P_trail",blade->add(u"P_trailParent",{0,.2f,0}),3);
        refer();
    }
    void refer() {
        if (!show) return;
        std::vector<std::pair<int,void *>> props;
        if (prop.object) props.emplace_back(0,&prop);
        show->props=dictionary_of(props);
        std::vector<std::pair<int,Companions::Reference>> list;
        for (int i=0;i<2;++i) if (effects[i]) list.push_back({i,{effects[i],effects[i]->uid,0}});
        show->effects=dictionary_of(list);
    }
    void finish() {
        if (!show) return;
        show->playing=false;
        show=nullptr;
        who.animation->request=nullptr;
        if (propParent) propParent->kill();
        propParent=nullptr;
        prop={};
        for (auto *&e:effects) if (e) {
            e->recycled=true;
            if (auto *t=node(e->target);t->name.ends_with(u"Parent")) t->kill();
            e=nullptr;
        }
    }
    void frame(float dt=frameTime) {
        clock+=dt;
        player.since+=dt;
        if (player.since>1) player.energy=std::min(player.energy+dt/3,3.f);
        if (player.exhausted && player.since>2) player.exhausted=false;
        if (next.name) {
            next.time+=next.length>0?dt/next.length:0;
            if ((blend+=dt)>.3f) {now=next;next={};}
        }
        if (now.name==dashLeft || now.name==dashRight) {
            if (!next.name || next.name==sprint) now.time+=dt/now.length;
            if (now.time>.9f && !next.name) {next={};next.name=sprint;blend=0;}
        }
        const auto &latest=next.name==dashLeft || next.name==dashRight?next:now;
        const float t=latest.time*latest.length;
        if (show) {
            auto *blade=node(prop.object)->find(u"blade");
            blade->local.rotation=camera::euler(0,clock*200,0);
            if (t>.5f && who.mover->mode==20) who.mover->mode=1;
            // A later effect makes its own place.
            if (t>.5f && blade->children.size()==1) blade->add(u"P_sparkParent");
            if (t>=2.4f) finish();
        }
        for (auto *e:living) if (!e->recycled && !e->loops && (e->left-=dt)<=0) e->recycled=true;
        place.z+=(player.sprinting?6.5f:2)*dt;
        root->local.position=place;
        animate(model);
    }
    // All that the game goes by, in one row.
    std::vector<float> ledger() const {
        return {player.energy,player.since,float(player.exhausted),float(player.sprinting),place.x,place.y,place.z,float(who.mover->mode),
                float(who.mover->moving),float(who.mover->gait->pressed),float(now.name),now.time,float(next.name),next.time,float(show!=nullptr),
                float(who.skills->skill),root->local.position.z,float(who.animation->request!=nullptr)};
    }
    int effects_alive(bool own) const {
        int n=0;
        for (const auto *e:living) n+=!e->recycled && (e->body && node(e->body)->copied)==own;
        return n;
    }
    Node *copy() const {
        for (auto *c:copies) if (c->native && !c->children.empty()) return c;
        return nullptr;
    }
};
Game *town;
void *squad[4];
bool throwing{};
int managerObject;
Array none{};

Transform world_pose(Node *n) {
    Transform t;
    std::vector<Node *> way;
    for (;n;n=n->up) way.insert(way.begin(),n);
    for (auto *w:way) t={t.position+camera::rotate(t.rotation,w->local.position),camera::normalize(t.rotation*w->local.rotation)};
    return t;
}
Node *clone(const Node *n,Node *up) {
    auto *c=new Node(*n);
    c->native=c;
    c->up=up;
    c->copied=true;
    for (auto &child:c->children) child=clone(child,c);
    return c;
}
struct FieldOf {const char *name;size_t offset;};
}
// The private calls of the engine, answered by the objects above.
struct ef::actor::Fake {static void connect(Engine &a) {
    static void *player[2]{nullptr,squad};
    a.squad=sizeof(void *);
    a.animatorAt=offsetof(Animation,animator);
    a.player.fn=[](const void *)->Object {return player;};
    a.mainCharacter.fn=[](const void *)->Object {return squad[0];};
    a.squadLoading.fn=[](Object,const void *) {return false;};
    a.slotCount.fn=[](Object,const void *) {return int32_t(4);};
    a.member.fn=[](Object,int32_t i,const void *)->Object {return squad[i];};
    a.released.fn=[](Object o,const void *) {return entity(o)->released;};
    a.animation.fn=[](Object o,const void *)->Object {return entity(o)->animation;};
    a.transform.fn=a.gameObject.fn=[](Object o,const void *)->Object {return o;};
    a.name.fn=[](Object o,const void *)->Object {return &node(o)->name;};
    a.parent.fn=[](Object o,const void *)->Object {return node(o)->up?object(node(o)->up):nullptr;};
    a.getPose.fn=[](Object o,Vec3 *p,Quat *q,const void *) {const auto t=world_pose(node(o));*p=t.position;*q=t.rotation;};
    a.getLocal.fn=[](Object o,Vec3 *p,Quat *q,const void *) {*p=node(o)->local.position;*q=node(o)->local.rotation;};
    a.setLocal.fn=[](Object o,Vec3 p,Quat q,const void *) {if (throwing) throw 1;node(o)->local={p,q};++node(o)->writes;};
}};
struct ef::state::Fake {static void connect(Reader &r) {
    r.instance.fn=[](const void *)->Object {return squad;};
    r.world=0;
    r.isLoading.fn=[](Object,const void *) {return town->loading;};
    r.loader=&squad;
}};
namespace {
void connect_fake(Module &s) {
    fake::bind(s.game.api);
    s.game.keep=s.game.api.gchandle_new_weakref;
    s.game.cachedPtr=fake::cachedPtr;
    s.game.api.string_new=[](const char *c)->void * {const std::string t(c);return new std::u16string(t.begin(),t.end());};
    s.game.object_class=[](Object o)->Object {return const_cast<void *>(static_cast<Managed *>(o)->klass);};
    // Fields of the lists are known by their offsets, statics by an address.
    s.game.fields.class_get_field_from_name=[](Object,const char *name)->Object {
        static FieldOf fields[]={{"_items",offsetof(List,items)},{"_size",offsetof(List,size)},{"_entries",offsetof(Dictionary,entries)},{"_count",offsetof(Dictionary,count)}};
        for (auto &f:fields) if (!std::strcmp(f.name,name)) return &f;
        return nullptr;
    };
    s.game.fields.field_get_offset=[](Object f) {return static_cast<FieldOf *>(f)->offset;};
    static int32_t states[5]{dashLeft,dashRight,plainDash,plainDash,sprint};
    s.game.fields.field_static_get_value=[](void *slot,void *out) {
        for (auto &state:states) if (slot==&state) {*static_cast<int32_t *>(out)=state;return;}
        void *manager=&managerObject;
        std::memcpy(out,&manager,sizeof manager);
    };
    actor::Fake::connect(s.actors);
    state::Fake::connect(s.scenes);
    auto &c=s.calls;
    c.left=&states[0];c.right=&states[1];c.plainLeft=&states[2];c.plainRight=&states[3];c.sprint=&states[4];
    c.animation.fn=[](Object o,const void *)->Object {return entity(o)->animation;};
    c.movement.fn=[](Object o,const void *)->Object {return entity(o)->mover;};
    c.gait.fn=[](Object o,const void *)->Object {return static_cast<Mover *>(o)->gait;};
    c.ability.fn=[](Object o,const void *)->Object {return entity(o)->skills;};
    c.model.fn=[](Object o,const void *)->Object {return entity(o)->mover;};
    c.extra.fn=[](Object o,const void *)->Object {return static_cast<Animation *>(o)->extra;};
    c.alive.fn=[](Object o,const void *) {return entity(o)->alive;};
    c.moving.fn=[](Object o,const void *) {return static_cast<Mover *>(o)->moving;};
    c.mode.fn=[](Object o,const void *) {return static_cast<Mover *>(o)->mode;};
    c.skill.fn=[](Object o,const void *) {return static_cast<Skills *>(o)->skill;};
    c.stunned.fn=[](Object o,const void *) {return static_cast<Skills *>(o)->stunned;};
    c.attacked.fn=[](Object o,const void *) {return static_cast<Skills *>(o)->attacked;};
    c.dashing.fn=[](Object o,const void *) {const auto *r=static_cast<Show *>(static_cast<Animation *>(o)->request);return r && r->script;};
    c.playing.fn=[](Object o,const void *) {return static_cast<Show *>(o)->playing;};
    c.animating.fn=[](Object o,int32_t layer,const void *) {
        const auto &m=static_cast<Animation *>(o)->montage;
        return layer<0?m[0] || m[1] || m[2]:m[size_t(layer)];
    };
    c.current.fn=[](Object,int32_t,const void *) {return town->now;};
    c.next.fn=[](Object,int32_t,const void *) {return town->next;};
    c.controller.fn=[](const void *)->Object {return &town->player;};
    c.sprinting.fn=[](Object o,const void *) {return static_cast<Player *>(o)->sprinting;};
    c.most.fn=[](Object,const void *) {return 3.f;};
    c.gameObject.fn=[](Object o,const void *)->Object {return o;};
    c.parent.fn=[](Object o,const void *)->Object {return node(o)->up?object(node(o)->up):nullptr;};
    c.name.fn=[](Object o,const void *)->Object {return &node(o)->name;};
    c.active.fn=[](Object o,const void *) {return node(o)->active;};
    c.childCount.fn=[](Object o,const void *) {return int32_t(node(o)->children.size());};
    c.child.fn=[](Object o,int32_t i,const void *)->Object {return object(node(o)->children[size_t(i)]);};
    s.at={offsetof(Animation,request),offsetof(Gait,pressed),offsetof(Gait,stick),offsetof(Skills,timer),offsetof(Player,energy),offsetof(Player,exhausted),
          offsetof(Player,since),offsetof(Extra,special),offsetof(Extra,kind),offsetof(Extra,config),offsetof(Config,dashes),offsetof(Show,commands),
          offsetof(Show,leaving),offsetof(Order,reason)};

    auto &k=s.companions.calls;
    k.description.fn=[](Object o,const void *)->Object {return static_cast<Show *>(o)->script;};
    k.visible.fn=[](Object o,const void *) {return static_cast<PropRecord *>(o)->visible;};
    k.load.fn=[](asset::PathHash h,Object,uint8_t,const void *) {
        asset::Handle out{};
        out.assetProxy=int(town->files.size())+1;
        town->files[out.assetProxy]=h.hash==77;
        return out;
    };
    k.done.fn=[](asset::Handle *,const void *) {return true;};
    k.failed.fn=[](asset::Handle *h,const void *) {return !town->files[h->assetProxy];};
    k.dispose.fn=[](asset::Handle *h,const void *) {town->files.erase(h->assetProxy);};
    k.copy.fn=[](Object o,Object under,bool inWorld,const void *)->Object {
        auto *c=clone(node(o),node(under));
        if (inWorld) return nullptr;
        node(under)->children.push_back(c);
        town->copies.insert(c);
        return object(c);
    };
    k.destroy.fn=[](Object o,const void *) {node(o)->kill();std::erase_if(town->copies,[](const Node *n) {return !n->native;});};
    k.setActive.fn=[](Object o,bool on,const void *) {node(o)->active=on;};
    k.enable.fn=k.enableCollider.fn=k.setKinematic.fn=[](Object,bool,const void *) {};
    k.componentsIn.fn=[](Object,Object type,bool,const void *)->Object {
        return type?&none:nullptr;
    };
    k.transform.fn=k.gameObject.fn=[](Object o,const void *)->Object {return o;};
    k.parent=c.parent;
    k.childCount=c.childCount;
    k.child=c.child;
    k.name=c.name;
    k.getLocal.fn=[](Object o,Vec3 *p,Quat *q,const void *) {*p=node(o)->local.position;*q=node(o)->local.rotation;};
    k.setLocal.fn=[](Object o,Vec3 p,Quat q,const void *) {node(o)->local={p,q};};
    k.effect.fn=[](Object manager,Object name,Object target,bool turns,Vec3 offset,Object,Object,const void *)->Companions::Reference {
        if (manager!=&managerObject || !node(target)->native) return {};
        auto *e=town->effect(static_cast<std::u16string *>(name)->c_str(),node(target),2.7f);
        e->offset=offset;
        e->turns=turns;
        node(e->body)->copied=true;
        ++town->created;
        return {e,e->uid,0};
    };
    k.uid.fn=[](Object o,const void *) {return static_cast<Effect *>(o)->uid;};
    k.pooled.fn=[](Object o,const void *) {return static_cast<Effect *>(o)->pooled;};
    k.recycled.fn=[](Object o,const void *) {return static_cast<Effect *>(o)->recycled;};
    k.valid.fn=[](Object,const void *) {return true;};
    k.loading.fn=[](Object o,const void *) {return static_cast<Effect *>(o)->loading;};
    k.finish.fn=[](Object o,bool,bool,const void *) {static_cast<Effect *>(o)->recycled=true;};
    k.emits.fn=[](Object,bool,const void *) {return true;};
    k.setPart.fn=[](Object,int32_t part,bool on,int32_t request,const void *) {
        if (!request) request=++town->request;
        town->requests[request]={part,on};
        return request;
    };
    k.releasePart.fn=[](Object,int32_t request,const void *) {town->requests.erase(request);};
    k.effects=&managerObject;
    k.prefabType=k.animatorType=k.colliderType=k.particleType=&classes[7];
    k.effectStep=&classes[EffectStep];
    k.propStep=&classes[PropStep];
    k.motionStep=&classes[MotionStep];
    k.partStep=&classes[PartStep];
    k.harmless={&classes[SoundStep]};
    k.className=[](Object)->const char * {return "HorseAnimDriverActData";};
    auto &at=s.companions.at;
    at.steps[0]=at.steps[1]=at.steps[2]=offsetof(Script,none);
    at.steps[3]=offsetof(Script,steps);
    at.cast=offsetof(Script,files);
    at.file=offsetof(File,hash);
    at.props=offsetof(Show,props);
    at.effects=offsetof(Show,effects);
    at.devOnly=offsetof(Step,devOnly);
    at.event=offsetof(Step,event);
    at.delay=offsetof(Step,delay);
    at.actor=at.part=offsetof(Step,index);
    at.effectShown=at.propShown=at.partShown=offsetof(Step,shown);
    at.material=offsetof(Step,material);
    at.holder=offsetof(Step,holder);
    at.allParts=offsetof(Step,all);
    at.object=offsetof(PropRecord,object);
    at.name=offsetof(Effect,name);
    at.body=offsetof(Effect,body);
    at.target=offsetof(Effect,target);
    at.offset=offsetof(Effect,offset);
    at.turns=offsetof(Effect,turns);
    at.scale=offsetof(Effect,scale);
    at.left=offsetof(Effect,left);
    at.loops=offsetof(Effect,loops);
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
}
void settings(Module &s,std::string_view text) {
    s.published=parse_settings(text);
    ++s.revision;
}
float bent(Node *model) {
    const auto t=motion::turn_of(model->find(u"Bip001 Spine")->local.rotation);
    return t.x*180/camera::pi;
}
// A new world with one character in it.
Game *fresh(Module &s,const std::function<void(Game &)> &prepare={}) {
    town=new Game;
    if (prepare) prepare(*town);
    town->model->name=town->name;
    squad[0]=&town->who;
    squad[1]=squad[2]=squad[3]=nullptr;
    s.lastDash=0;
    s.lastTime=0;
    for (int i=0;i<5;++i) {town->frame();tick(&managerObject,frameTime);}
    return town;
}
void run(float seconds,float dt=frameTime) {for (float t=0;t<seconds;t+=dt) {town->frame(dt);tick(&managerObject,dt);}}
bool holds(const Module &s) {return s.phase==Module::Holding;}
}

int main() {
    auto &s=mod();
    connect_fake(s);
    void *const actors=&managerObject;

    // Switched off, nothing is read and nothing is written.
    auto *g=fresh(s);
    g->dash();
    run(1);
    CHECK(s.phase==Module::Idle && !s.body.animator && !s.writes && fake::handles().empty());

    // The game's own books are the same with and without the module, frame by
    // frame, over dashes, a long sprint and the recovery of the energy.
    const auto play=[&](bool on,float dt) {
        fresh(s);
        settings(s,on?"[dash]\nenabled=on\n":"[dash]\nenabled=off\n");
        std::vector<std::vector<float>> books;
        for (int f=0;float(f)*dt<14;++f) {
            if (f==int(.5f/dt) || f==int(6/dt)) town->dash(f==int(6/dt)?dashRight:dashLeft);
            if (f==int(11/dt)) town->player.sprinting=town->who.mover->gait->pressed=false;
            town->frame(dt);
            books.push_back(town->ledger());
            tick(actors,dt);
            books.push_back(town->ledger());
        }
        return books;
    };
    for (const float dt:{1/60.f,1/144.f,1/25.f}) {
        const auto plain=play(false,dt);
        const auto before=s.holds.load();
        const auto held=play(true,dt);
        CHECK(s.holds.load()-before==2 && plain==held);
    }
    CHECK(s.failures==0);

    // The picture: it stays in the air without a jump from frame to frame,
    // with its prop and its effects, until the key is let go.
    settings(s,"[dash]\nenabled=on\n");
    g=fresh(s);
    g->dash();
    float lowest=90,widestTurn=0,widestStep=0;
    Transform last{};
    Vec3 foot{};
    for (int f=0;f<60*8;++f) {
        g->frame();
        const auto native=g->model->find(u"Bip001 Spine")->local;
        tick(actors,frameTime);
        const auto now=g->model->find(u"Bip001 Spine")->local;
        const auto toe=g->tip(u"Bip001 L Foot");
        if (f>30) {
            const auto turn=motion::turn_of(now.rotation*Quat{-last.rotation.x,-last.rotation.y,-last.rotation.z,last.rotation.w});
            widestTurn=std::max(widestTurn,std::sqrt(camera::dot(turn,turn))*180/camera::pi);
            const auto way=toe-foot;
            widestStep=std::max(widestStep,std::sqrt(camera::dot(way,way)));
            lowest=std::min(lowest,bent(g->model));
        }
        last=now;
        foot=toe;
        if (f>150) CHECK(holds(s) && !camera::same_rotation(native.rotation,now.rotation));
        // The prop is seen exactly once in every frame, and both effects.
        if (holds(s)) {
            auto *copy=g->copy();
            CHECK(copy && copy->active!=(g->show && g->prop.visible) && copy->up==g->model->find(u"WepR"));
            CHECK(g->effects_alive(false)+g->effects_alive(true)>=2 && g->effects_alive(true)<=4);
        } else CHECK(g->copies.empty() && (f>150 || g->show));
    }
    CHECK(lowest>40 && widestTurn<3 && widestStep<.04f && s.laps>3);
    // The prop of the copy turns on, as it did in the take.
    CHECK(!g->show && g->copy()->find(u"blade")->local.rotation.y!=0 && g->created>=4);
    // The wing is not in the sprint's clip. Its last pose of the game comes
    // back. What nobody moved was never written, and neither was the face.
    auto *wing=g->model->find(u"wing");
    CHECK(wing->writes && !g->model->find(u"buckle")->writes && !g->model->find(u"eye_L")->writes && !g->model->find(u"P_sheath(Clone)")->writes && !g->model->writes && !g->root->writes);
    g->who.mover->gait->pressed=false;
    g->frame();
    tick(actors,frameTime);
    CHECK(s.phase==Module::Idle && s.fading && s.released[size_t(Release::KeyUp)]>=1 && g->copies.empty() && !g->effects_alive(true));
    const auto wingLast=wing->local;
    for (int f=0;f<30;++f) {
        g->frame();
        const auto native=g->model->find(u"Bip001 Spine")->local;
        tick(actors,frameTime);
        if (f>=16) CHECK(camera::same_rotation(native.rotation,g->model->find(u"Bip001 Spine")->local.rotation));
    }
    CHECK(!s.fading && !camera::same_rotation(wingLast.rotation,{0,0,0,1}) && s.companions.counts.copies==s.companions.counts.destroyed);
    CHECK(g->files.empty() && s.companions.counts.files==s.companions.counts.closed);

    // Each reason lets go in the very frame, and nothing stays behind.
    const std::vector<std::pair<Release,std::function<void(Game &)>>> reasons{
        {Release::KeyUp,[](Game &w) {w.who.mover->gait->pressed=false;}},
        {Release::Exhausted,[](Game &w) {w.player.exhausted=true;w.player.since=-9;}},
        {Release::Stopped,[](Game &w) {w.player.sprinting=false;}},
        {Release::Stopped,[](Game &w) {w.who.mover->moving=false;}},
        {Release::Switched,[](Game &) {static Game other;squad[1]=squad[0];squad[0]=&other.who;}},
        {Release::Hit,[](Game &w) {w.who.skills->attacked=true;}},
        {Release::Hit,[](Game &w) {w.who.skills->stunned=true;}},
        {Release::Hit,[](Game &w) {w.who.mover->mode=16;}},
        {Release::Skill,[](Game &w) {w.who.skills->skill=true;}},
        {Release::Action,[](Game &w) {w.who.animation->montage[0]=true;}},
        {Release::Action,[](Game &w) {w.who.animation->montage[2]=true;}},
        {Release::Jump,[](Game &w) {w.who.mover->mode=3;}},
        {Release::Fall,[](Game &w) {w.who.mover->mode=2;}},
        {Release::Teleport,[](Game &w) {w.place.x+=50;}},
        {Release::Teleport,[](Game &w) {w.who.mover->mode=8;}},
        {Release::Scene,[](Game &w) {w.loading=true;}},
        {Release::Hidden,[](Game &w) {w.model->active=false;}},
        {Release::Dead,[](Game &w) {w.who.alive=false;}},
        {Release::Gone,[](Game &w) {w.who.released=true;}},
        {Release::Gone,[](Game &w) {w.model->native=nullptr;}},
        {Release::Turn,[](Game &w) {w.who.mover->mode=21;}},
        {Release::Climb,[](Game &w) {w.who.mover->mode=17;}},
        {Release::Unknown,[](Game &w) {w.who.mover->mode=14;}},
        {Release::Unknown,[](Game &w) {w.now={};w.now.name=strange;w.next={};}},
        {Release::Again,[](Game &w) {w.dash(dashRight);}},
        {Release::Again,[](Game &w) {w.dash(dashLeft);}},
        {Release::Again,[](Game &w) {w.next={};w.next.name=plainDash;}},
        {Release::Ended,[](Game &w) {auto *other=new Show;other->playing=true;w.who.animation->request=other;}},
        {Release::Off,[](Game &) {settings(mod(),"[dash]\nenabled=on\nchr_0013_aglina=off\n");}},
        {Release::Off,[](Game &) {settings(mod(),"[dash]\nenabled=off\n");}},
    };
    for (size_t i=0;i<reasons.size();++i) {
        // Early, while the game still plays its clip, and long after.
        for (const float when:{2.2f,5.f}) {
            settings(s,"[dash]\nenabled=on\n");
            g=fresh(s);
            g->dash();
            run(when);
            if (!holds(s)) {std::cerr<<"row "<<i<<" does not hold after "<<when<<"\n";return 1;}
            const auto &[reason,cause]=reasons[i];
            const auto before=s.released[size_t(reason)].load();
            cause(*g);
            g->frame();
            tick(actors,frameTime);
            if (holds(s) || s.released[size_t(reason)]!=before+1) {std::cerr<<"row "<<i<<" keeps the motion or gives another reason\n";return 1;}
            if (!g->copies.empty() || g->effects_alive(true) || !g->requests.empty() || s.companions.held()) {
                std::cerr<<"row "<<i<<" leaves something behind after "<<when<<"\n";
                return 1;
            }
            run(.5f);
            CHECK(s.failures==0);
            // Again begins a new dash, which goes on in its turn.
            if (reason==Release::Again && g->now.name!=plainDash) {run(2);CHECK(holds(s));}
        }
    }

    // An order to leave that is not the end of the dash counts while the
    // game's own performance lasts. The order to end the dash does not.
    settings(s,"[dash]\nenabled=on\n");
    for (const int32_t order:{12,2}) {
        g=fresh(s);
        g->dash();
        run(1);
        g->show->commands=list_of({new Order{{},order}});
        run(1.3f);
        CHECK(holds(s)==(order==12));
    }
    g=fresh(s);
    g->dash();
    run(1);
    g->finish();
    run(3);
    CHECK(!holds(s) && s.early[size_t(Release::Ended)]>=2);

    // With its last energy a character dashes once, and that is all.
    g=fresh(s);
    g->player.energy=1;
    g->dash();
    CHECK(g->player.exhausted);
    g->player.since=-9; // does not recover here
    run(4);
    CHECK(!holds(s) && s.early[size_t(Release::Exhausted)]>=1 && bent(g->model)<25);

    // Let go of before the picture would go on alone, or not at the start.
    g=fresh(s);
    g->dash();
    run(1);
    g->who.mover->gait->pressed=false;
    const auto untouched=s.writes.load();
    run(3);
    CHECK(!holds(s) && s.writes==untouched);

    // A game that stands still shows the same picture again.
    g=fresh(s);
    g->dash();
    run(4);
    CHECK(holds(s));
    const auto still=g->model->find(u"Bip001 Spine")->local;
    for (int f=0;f<5;++f) {g->animate(g->model);tick(actors,0);}
    CHECK(holds(s) && camera::same_rotation(still.rotation,g->model->find(u"Bip001 Spine")->local.rotation));
    g->who.mover->gait->pressed=false;
    tick(actors,0);
    run(1);
    CHECK(!holds(s) && !s.fading);

    // Who is not known is watched once and explained, and goes on only when
    // the settings name it.
    g=fresh(s,[](Game &w) {w.name=u"chr_0099_new_postmodel";});
    run(1.1f);
    g->dash();
    run(4);
    CHECK(!holds(s) && s.known.at("chr_0099_new").support==Support::Untested && !s.known.at("chr_0099_new").on);
    settings(s,"[dash]\nenabled=on\nchr_0099_new=on\n");
    g->dash();
    run(3);
    CHECK(holds(s) && s.known.at("chr_0099_new").on);
    g->who.mover->gait->pressed=false;
    run(1);

    // Parts of the model stay through the game's own requests, effects of the
    // end are ended, and both are given back.
    g=fresh(s,[](Game &w) {
        w.name=u"chr_0098_mech";
        w.script={step(PartStep,1,0),step(PartStep,2,0,false),step(EffectStep,0,0),step(EffectStep,1,1.9f),step(PartStep,1,2.2f,false)};
    });
    settings(s,"[dash]\nenabled=on\nchr_0098_mech=on\n");
    g->dash();
    g->prop.visible=false;
    g->effects[1]->shows=false;
    run(1.8f);
    CHECK(holds(s) && g->requests.size()==2);
    for (const auto &[_,part]:g->requests) CHECK(part.second==(part.first==1));
    // The late effect is there from the start in this little game, so it was
    // left alone before and is ended now.
    run(.3f);
    CHECK(holds(s) && s.companions.counts.ended>=1);
    g->who.mover->gait->pressed=false;
    run(.5f);
    CHECK(g->requests.empty());

    // What cannot go on is not begun: a mount on its own, and a surface that
    // the game changes for the time of the dash.
    for (const bool mount:{true,false}) {
        g=fresh(s,[&](Game &w) {
            w.name=mount?u"chr_0097_rider":u"chr_0096_ink";
            w.mounted=mount;
            if (!mount) w.script.push_back(step(EffectStep,1,0,true,true)),std::swap(w.script[3],w.script.back());
        });
        settings(s,"[dash]\nenabled=on\nchr_0097_rider=on\nchr_0096_ink=on\n");
        const auto before=s.refused.load();
        g->dash();
        run(4);
        CHECK(!holds(s) && s.refused==before+1 && g->copies.empty() && !g->effects_alive(true));
        // It would be the same the next time, so there is no next time.
        const auto &known=s.known.at(mount?"chr_0097_rider":"chr_0096_ink");
        CHECK(known.support==Support::No && !known.on && known.reason==(mount?"a prop stands on its own":"changes the surface of the model"));
        g->dash();
        run(4);
        CHECK(!holds(s) && s.refused==before+1);
    }
    g=fresh(s,[](Game &w) {w.name=u"chr_0095_horse";w.script.push_back(step(StrangeStep,0,0));});
    settings(s,"[dash]\nenabled=on\nchr_0095_horse=on\n");
    g->dash();
    run(4);
    CHECK(!holds(s) && s.known.at("chr_0095_horse").support==Support::No && s.known.at("chr_0095_horse").reason=="has HorseAnimDriver");

    // The engine throws: the hold ends, the next dash may try again, and
    // after many failures the module stops.
    settings(s,"[dash]\nenabled=on\n");
    g=fresh(s);
    g->dash();
    run(3);
    CHECK(holds(s));
    throwing=true;
    run(.05f);
    throwing=false;
    CHECK(!holds(s) && s.failures>=1 && g->copies.empty() && s.released[size_t(Release::Failed)]==1);
    g->dash();
    run(3);
    CHECK(holds(s));

    // A dash out of a held motion costs what every dash costs, and the energy
    // comes back at the game's own pace.
    for (const bool held:{true,false}) {
        const auto &side=s.energy.side(held);
        CHECK(side.costs>=4 && std::abs(side.paid-side.costs)<.02*side.costs && std::abs(side.by[3].gain/side.by[3].time-1/3.)<.01);
    }

    // The reply and the log tell it all.
    run(1.1f);
    auto told=status();
    CHECK(told.state=="active" && told.enabled==s.shown.enabled && told.holding=="chr_0013_aglina" && told.holds==s.holds && !told.released.empty());
    std::ostringstream log;
    report(log);
    CHECK(log.str().find("Dash active holds=")!=std::string::npos && log.str().find("chr_0013_aglina verified on")!=std::string::npos &&
          log.str().find("Dash energy held [")!=std::string::npos && log.str().find("repeats ")!=std::string::npos);
    std::cout<<log.str();

    // Switched off in the middle, the character and every handle are given
    // back after the fade, and no frame costs anything.
    settings(s,"[dash]\nenabled=off\n");
    run(1);
    const auto writes=s.writes.load();
    run(.2f);
    CHECK(!holds(s) && !s.body.animator && s.writes==writes && fake::handles().empty() && g->files.empty());
    return 0;
}
