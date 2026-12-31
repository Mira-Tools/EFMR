#include "fake_engine.h"
#include "game/engine_material.cpp"
#include <iostream>
#include <map>

using namespace ef;
using namespace ef::materials;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
struct Material : fake::Object {
    std::map<int32_t,float> floats;
    std::map<std::u16string,bool> keywords;
    Material *source{};
};
struct Renderer : fake::Object {
    fake::Object mesh;
    std::vector<void *> materials;
};
// A helper with its renderers. The first bytes after the object hold
// whether it is ready, then the controller of its effects.
struct Helper : fake::Object {
    bool started=true;
    void *controller{};
    std::vector<void *> renderers;
};
struct Array {std::vector<void *> items;};
// The game's own copies while an effect plays, as deep as it keeps them.
struct Dict {int32_t count;std::map<void *,void *> made;std::map<int32_t,bool> driven;};
struct Group {Dict *made,*floats,*keywords;};
struct List {void *items;int32_t size;};
struct Meshes {List *groups;};
struct Controller {Meshes *meshes;};
size_t offset_of(std::string_view name) {
    return name=="_size"?offsetof(List,size):name=="floatProperties"?offsetof(Group,floats):
        name=="keywordStates"?offsetof(Group,keywords):0;
}
Material *material(void *o) {return static_cast<Material *>(static_cast<fake::Object *>(o));}
Renderer *renderer(void *o) {return static_cast<Renderer *>(static_cast<fake::Object *>(o));}
Helper *helper_of(void *o) {return static_cast<Helper *>(static_cast<fake::Object *>(o));}
void *object(fake::Object *o) {return o;}
std::vector<void *> squadHelpers;
unsigned made,collected,sets;
int player[2];

void connect_fake(Fx &s) {
    fake::bind(s.api);
    s.api.string_new=[](const char *t)->Object {return new std::u16string(t,t+std::strlen(t));};
    s.scene.api=&s.api;
    s.scene.cachedPtr=fake::cachedPtr;
    s.scene.name.fn=[](Object o,const void *)->Object {return &static_cast<fake::Object *>(o)->name;};
    s.scene.length.fn=[](Object o,const void *) {return int32_t(static_cast<Array *>(o)->items.size());};
    s.scene.valueAt.fn=[](Object o,int32_t i,const void *) {return static_cast<Array *>(o)->items[size_t(i)];};
    s.scene.classType=s.scene.typeObject=[](Object o)->Object {return o;};
    static int kinds[2];
    s.renderers.skinned=&kinds[0];
    s.renderers.objectClass=[](Object)->Object {return &kinds[0];};
    s.renderers.children.fn=[](Object h,Object,bool,const void *)->Object {return new Array{helper_of(h)->renderers};};
    s.renderers.skinnedMesh.fn=[](Object r,const void *)->Object {return object(&renderer(r)->mesh);};
    s.renderers.materials.fn=[](Object r,const void *)->Object {return new Array{renderer(r)->materials};};
    s.renderers.setMaterials.fn=[](Object r,Object a,const void *) {++sets;renderer(r)->materials=static_cast<Array *>(a)->items;};
    s.setValue.fn=[](Object a,Object v,int32_t i,const void *) {static_cast<Array *>(a)->items[size_t(i)]=v;};
    s.create=[](Object)->Object {++made;return object(new Material);};
    s.keep=[](Object o,bool) {return fx().api.gchandle_new_weakref(o,false);};
    s.copy.fn=[](Object to,Object from,const void *) {
        const auto native=material(to)->native;
        *material(to)=*material(from);
        material(to)->native=native;
        material(to)->source=material(from);
    };
    s.setName.fn=[](Object o,Object name,const void *) {static_cast<fake::Object *>(o)->name=*static_cast<std::u16string *>(name);};
    s.propertyId.fn=[](Object name,const void *) {return int32_t(static_cast<std::u16string *>(name)->back());};
    s.has.fn=[](Object m,int32_t id,const void *) {return material(m)->floats.contains(id);};
    s.getFloat.fn=[](Object m,int32_t id,const void *) {return material(m)->floats[id];};
    s.setFloat.fn=[](Object m,int32_t id,float v,const void *) {material(m)->floats[id]=v;};
    s.keywordOn.fn=[](Object m,Object k,const void *) {return material(m)->keywords[*static_cast<std::u16string *>(k)];};
    s.keywordEnable.fn=[](Object m,Object k,const void *) {material(m)->keywords[*static_cast<std::u16string *>(k)]=true;};
    s.keywordDisable.fn=[](Object m,Object k,const void *) {material(m)->keywords[*static_cast<std::u16string *>(k)]=false;};
    s.squad.squad=0;
    s.squad.player.fn=[](const void *)->Object {static void *p=player;return &p;};
    s.squad.loading.fn=[](Object,const void *) {return false;};
    s.squad.count.fn=[](Object,const void *) {return int32_t(squadHelpers.size());};
    s.squad.member.fn=[](Object,int32_t i,const void *) {return squadHelpers[size_t(i)];};
    s.squad.model.fn=s.helper.fn=[](Object o,const void *) {return o;};
    s.helpers.started=offsetof(Helper,started);
    s.helpers.collect.fn=[](Object h,const void *) {++collected;collecting(h);};
    s.effect.controller=offsetof(Helper,controller);
    s.effect.meshes=s.effect.groups=0;
    s.effect.usable=true;
    s.fields.class_get_field_from_name=[](Object,const char *name)->Object {return const_cast<char *>(name);};
    s.fields.field_get_offset=[](Object f) {return offset_of(static_cast<const char *>(f));};
    s.api.class_get_methods=[](Object,Object *at)->Object {
        static const char *names[]={"TryGetValue","ContainsKey"};
        const auto i=reinterpret_cast<uintptr_t>(*at);
        *at=reinterpret_cast<Object>(i+1);
        return i<2?const_cast<char *>(names[i]):nullptr;
    };
    s.api.class_get_parent=[](Object)->Object {return nullptr;};
    s.api.method_get_name=[](Object m) {return static_cast<const char *>(m);};
    s.api.method_get_param_count=[](Object m) {return static_cast<const char *>(m)[0]=='T'?2u:1u;};
    s.api.runtime_invoke=[](Object m,Object d,Object *args,Object *)->Object {
        static bool answer;
        auto &dict=*static_cast<Dict *>(d);
        if (static_cast<const char *>(m)[0]=='T') {
            const auto found=dict.made.find(args[0]);
            answer=found!=dict.made.end();
            if (answer) *static_cast<Object *>(args[1])=found->second;
        } else answer=dict.driven.contains(*static_cast<int32_t *>(args[0]));
        return &answer;
    };
    s.api.object_unbox=[](Object o)->Object {return o;};
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
}

int run() {
    auto &s=fx();
    connect_fake(s);
    using P=EngineMaterial::Property;
    auto rules=[&](std::vector<EngineMaterial> r) {
        s.publishedRules=std::move(r);
        s.publishedValues.clear();
        for (const auto &rule:s.publishedRules) s.publishedValues.push_back({false,std::vector<Value>(rule.properties.size())});
        ++s.publishedLayout;
        ++s.revision;
    };
    auto value=[&](size_t rule,std::vector<float> v) {
        s.publishedValues[rule].active=!v.empty();
        for (size_t i=0;i<v.size();++i) s.publishedValues[rule].values[i]={v[i]};
        ++s.revision;
    };
    auto step=[&](bool scan=false) {if (scan) s.nextScan=0;materials::tick(nullptr,0);};

    Material cloth,skin;
    cloth.name=u"M_cloth";
    cloth.floats={{'S',.5f},{'E',0.f}};
    skin.floats={{'S',.1f}};
    Renderer body,face;
    body.mesh.name=u"S_actor_demo_cloth_01_lod0 Instance";
    body.materials={object(&skin),object(&cloth)};
    face.mesh.name=u"S_actor_demo_face_01_lod0";
    face.materials={object(&skin)};
    Helper helper;
    helper.renderers={object(&body),object(&face)};

    // Without rules the game's collecting is only passed on.
    collecting(object(&helper));
    CHECK(!made && !sets);
    rules({{"a.efvk","one",{"s_actor_demo_cloth_01_LOD0"},1,{{P::Float,"_S"},{P::Keyword,"_COAT"}}},
           {"a.efvk","two",{"S_actor_demo_cloth_01_lod0"},1,{{P::Float,"_S"},{P::Float,"_E"},{P::Float,"_Q"}}},
           {"a.efvk","far",{"S_actor_demo_cloth_01_lod0"},7,{{P::Float,"_S"}}}});
    value(0,{.9f,1});
    collecting(object(&helper));
    const auto own=material(body.materials[1]);
    // The copy is in place, with its values, before the game looks.
    CHECK(made==1 && own!=&cloth && own->source==&cloth && own->name==u"M_cloth" && own->floats['S']==.9f && own->keywords[u"_COAT"]);
    CHECK(body.materials[0]==object(&skin) && face.materials[0]==object(&skin) && cloth.floats['S']==.5f && sets==1);
    // Collected again, for instance by a pooled model: the same copy.
    collecting(object(&helper));
    CHECK(made==1 && sets==1);
    step(true);
    CHECK(!collected && s.copies.size()==1);

    // Two sections on one material. A property it lacks is left out.
    value(1,{.2f,3,1});
    step();
    CHECK(own->floats['S']==.9f && own->floats['E']==3 && !own->floats.contains('Q'));
    value(0,{});
    step();
    CHECK(own->floats['S']==.2f && !own->keywords[u"_COAT"]);
    value(1,{});
    step();
    CHECK(own->floats['S']==.5f && own->floats['E']==0 && s.heldCount==0);

    // While an effect plays, the game's copy follows, except for what the
    // effect itself drives.
    {
        Material twin=*own;
        twin.native=&twin;
        Dict made{1,{{object(own),object(&twin)}},{}},none{0,{},{}},driven{1,{},{{'E',true}}};
        Group playing{&made,&driven,nullptr},idle{&none,&none,nullptr};
        Array groups{{&idle,&playing}};
        List list{&groups,2};
        Meshes meshes{&list};
        Controller controller{&meshes};
        helper.controller=&controller;
        value(1,{.2f,3,1});
        step();
        CHECK(own->floats['E']==3 && twin.floats['S']==.2f && twin.floats['E']==0 && s.effectWrites==1);
        value(1,{});
        step();
        CHECK(twin.floats['S']==.5f && s.effectWrites==2);
        helper.controller=nullptr;
    }

    // A clone of the model shares the copy, which stays with its owner.
    Renderer clone=body;
    clone.native=&clone;
    Helper twin;
    twin.renderers={object(&clone)};
    collecting(object(&twin));
    CHECK(made==1 && s.copies.size()==1 && s.scene.target(s.copies[0].renderer)==object(&body));

    // A model of the squad that was there before the rules is collected
    // once more, and only if a rule means it.
    Renderer late;
    late.mesh.name=body.mesh.name;
    late.materials={object(&skin),object(&cloth)};
    Helper present,unrelated;
    present.renderers={object(&late)};
    unrelated.renderers={object(&face)};
    squadHelpers={object(&present),object(&unrelated),object(&helper)};
    step(true);
    step(true);
    CHECK(collected==1 && made==2 && late.materials[1]!=object(&cloth));

    // A reload with other sections keeps the copy and its originals.
    value(1,{.2f,3,1});
    step();
    rules({{"b.efvk","new",{"S_actor_demo_cloth_01_lod0"},1,{{P::Float,"_E"}}}});
    value(0,{7});
    step(true);
    CHECK(own->floats['S']==.5f && own->floats['E']==7 && made==2 && collected==1);
    // No sections: the originals return and dead renderers are forgotten.
    rules({});
    step();
    CHECK(own->floats['E']==0);
    for (fake::Object *o:std::initializer_list<fake::Object *>{&body,&late,&clone}) o->native=nullptr;
    step(true);
    CHECK(s.copies.empty());
    return 0;
}
}

int main() {return run();}
