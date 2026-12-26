#include "game/actor_lod_state.h"
#include <iostream>
#include <deque>
using namespace ef::lod::actors;
using namespace ef::lod::actors::detail;
#define CHECK(x) do {if (!(x)) {std::cerr<<__LINE__<<" " #x "\n";return 1;}} while (false)

namespace {
struct Node {
    Object native=this;
    Object mesh=this;
    Node *owner{};
    std::u16string name;
    bool active=true,enabled=true,hidden=false;
    int children{};
};
Node *node(Object p) {return static_cast<Node *>(p);}
std::vector<Object> handles{nullptr};
std::vector<Object> children;
unsigned writes{},reads{},scans{};
Node actor,other,klass;

void bind(State &s,ef::uid::UnityApi &api) {
    s.cached=0;s.api=&api;s.skinned=&klass;
    api.gchandle_new_weakref=[](Object p,bool){handles.push_back(p);return uint32_t(handles.size()-1);};
    api.gchandle_free=[](uint32_t h){handles[h]=nullptr;};
    api.gchandle_get_target=[](uint32_t h){++reads;return handles.at(h);};
    api.string_length=[](Object p){return int(node(p)->name.size());};
    api.string_chars=[](Object p){return node(p)->name.c_str();};
    api.runtime_invoke=[](Object,Object,Object *,Object *)->Object {++scans;return &children;};
    s.length.fn=[](Object,const void *){return int(children.size());};
    s.valueAt.fn=[](Object,int i,const void *){return children.at(i);};
    s.animator=s.renderer=&klass;
    s.classType=s.typeObject=[](Object p){return p;};
    s.objectClass=[](Object)->Object{return &klass;};
    s.gameObject.fn=s.transform.fn=s.name.fn=[](Object p,const void *){return p;};
    s.parent.fn=[](Object p,const void *)->Object{return node(p)->owner;};
    s.childCount.fn=[](Object p,const void *){return node(p)->children;};
    s.ancestor.fn=[](Object p,Object,bool,const void *)->Object{return node(p)->owner;};
    s.skinMesh.fn=[](Object p,const void *){return node(p)->mesh;};
    s.shadowMode.fn=[](Object,const void *){return 1;};
    s.vertexCount.fn=[](Object,const void *){return 100;};
    s.group.fn=[](Object,const void *)->Object{return nullptr;};
    s.active.fn=[](Object p,const void *){return node(p)->active && (!node(p)->owner || node(p)->owner->active);};
    s.activeSelf.fn=[](Object p,const void *){return node(p)->active;};
    s.enabled.fn=[](Object p,const void *){return node(p)->enabled;};
    s.hidden.fn=[](Object p,const void *){return node(p)->hidden;};
    s.setHidden.fn=[](Object p,bool value,const void *){++writes;node(p)->hidden=value;};
    s.setEnabled.fn=[](Object p,bool value,const void *){++writes;node(p)->enabled=value;};
    s.setActive.fn=[](Object p,bool value,const void *){++writes;node(p)->active=value;};
}
}

int main() {
    CHECK(!identify(u"S_scene_cloth_01_lod1") && !identify(u"S_actor_name_hair_01_lod"));
    CHECK(identify(u"S_actor_typhoea_brow_01_lod0")->kind==Kind::Eye);
    CHECK(identify(u"S_actor_pelica_iris_l_01_lod0")->actor()=="s_actor_pelica");
    CHECK(identify(u"S_actor_purrchena_eye_03_lod0")->kind==Kind::Other);
    ef::uid::UnityApi api;
    State s;bind(s,api);
    std::deque<Node> pool;
    auto add=[&](const char16_t *key,Node &owner=actor)->Node& {
        auto &n=pool.emplace_back();n.owner=&owner;n.name=key;
        children.push_back(&n);
        return n;
    };
    auto &hair=add(u"S_actor_endminf_hair_01_lod0");
    auto &l1=add(u"S_actor_endminf_hair_01_lod1");
    auto &l2=add(u"S_actor_endminf_hair_01_lod2");
    auto &l3=add(u"S_actor_endminf_hair_01_lod3");
    auto &separate=add(u"S_actor_endminf_hair_01_lod1",other);
    auto &body=add(u"S_actor_wulfa_body_01_lod0");
    body.enabled=false;body.active=false;
    auto &low=add(u"S_actor_wulfa_body_01_lod3");
    auto &face=add(u"S_actor_aglina_face_01_lod0");
    auto &eye=add(u"S_actor_aglina_iris_01_lod0");eye.enabled=false;
    auto &unrelated=add(u"S_actor_aglina_iris_01_lod0",other);unrelated.enabled=false;
    auto &prop=add(u"S_prop_house_cloth_01_lod1");
    auto &disabled=add(u"S_actor_wulfa_cloth_01_lod0");disabled.enabled=false;
    s.collect(&actor);s.enforce();
    CHECK(l1.hidden && l2.hidden && l3.hidden && !hair.hidden && !separate.hidden && !prop.hidden);
    CHECK(body.enabled && body.active && low.hidden && !disabled.enabled);
    CHECK(eye.enabled && !unrelated.enabled && s.missing==1);
    // The other copy's inactive high mesh arrives later.
    auto &late=add(u"S_actor_endminf_hair_01_lod0",other);
    late.hidden=true;
    s.recover();s.enforce();
    CHECK(!late.hidden && separate.hidden && !s.missing);
    const auto saved=writes;
    reads=0;
    for (int i=0;i<1000;++i) CHECK(!s.changed());
    CHECK(reads==4000 && writes==saved && scans==2);
    s.visibility(&hair,true,true);
    CHECK(!s.changed());
    l2.hidden=false;
    s.visibility(&l2,false,false);
    CHECK(s.changed());
    s.enforce();
    CHECK(l2.hidden);
    // The game replaces a pooled renderer's mesh, then destroys a face.
    Node scene;scene.name=u"S_scene_leaf_01_lod0";hair.mesh=&scene;hair.name.clear();
    face.native=nullptr;
    for (int i=0;i<5;++i) if (s.changed()) s.enforce();
    CHECK(!l1.hidden && !l2.hidden && !l3.hidden && !eye.enabled);
    s.clear();
    CHECK(!body.enabled && !body.active && !low.hidden && late.hidden && !separate.hidden);
    CHECK(s.parts.empty() && !s.errors);
    std::cout<<"same-instance LOD, hidden eyes, late arrival, stable cost, pooling and release OK\n";
    return 0;
}
