#include "fake_engine.h"
#include "game/ink_look.cpp"
#include <iostream>
#include <sstream>

using namespace ef;
using namespace ef::ink;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
std::u16string wide(std::string_view s) {return {s.begin(),s.end()};}
bool resourcesReady,refuse;
std::vector<int64_t> asked;
std::u16string result;
unsigned stores;

// The tables decide by hash alone, so check them against known pairs.
int tables() {
    static_assert(prefab_hash(weapons,"wpn_sword_0021")==453007048975255475 && targets[InkSword].hash()==150471484204821180);
    static_assert(prefab_hash(characters,"chr_0003_endminf_postmodel")==908249643433762946 &&
                  targets[InkFemale].hash()==428420327571254834);
    static_assert(prefab_hash(characters,"chr_0002_endminm_postmodel")==796872092643041424 &&
                  targets[InkMale].hash()==346739328816472612);
    auto weapon=[](std::string_view name) {return find_path(Weapon,wide(std::string(weapons).append(name)));};
    auto character=[](std::string_view name) {return find_path(Character,wide(std::string(characters).append(name)));};
    CHECK(weapon("wpn_sword_0021.prefab")==InkSword && weapon("WPN_Sword_0021.PREFAB")==InkSword);
    for (const auto *name:{"wpn_sword_0021_refined.prefab","wpn_sword_0021_ink.prefab","wpn_sword_0022.prefab","wpn_sword_0021"})
        CHECK(!weapon(name));
    CHECK(character("chr_0003_endminf_postmodel.prefab")==InkFemale && character("chr_0002_endminm_postmodel.prefab")==InkMale);
    for (const auto *name:{"chr_0003_endminfink_postmodel.prefab","chr_0002_endminmink_postmodel.prefab","chr_0003_endminfunmasked_postmodel.prefab",
             "chr_0002_endminmunmasked_postmodel.prefab","chr_0003_endminf_postmodel_ECS.prefab","chr_0004_pelica_postmodel.prefab",
             "chr_0003_endminf_uimodel.prefab"}) CHECK(!character(name));
    // All 30 effects have a target, in any case, and no target is swapped again.
    size_t used=0;
    std::array<bool,TargetCount> seen{};
    for (const auto &[name,target]:effectNames) {
        auto upper=wide(name);
        for (auto &c:upper) if (c>=u'a' && c<=u'z') c-=32;
        CHECK(find_effect(wide(name))==target && find_effect(upper)==target);
        used+=!seen[target];
        seen[target]=true;
    }
    CHECK(std::size(effectNames)==30 && used==17 && find_effect(u"p_endminf_combo_skill_01_trail")==InkTrail);
    for (size_t i=InkStart1;i<TargetCount;++i) CHECK(!find_effect(wide(targets[i].name)) && targets[i].text()==targets[i].name);
    CHECK(targets[InkTrail].hash()==316383932698123126 && targets[InkBash].hash()==1002572456740580783);
    for (const auto *name:{"","p_","p_endminm_attack_01_start","p_endminf_skill_01_start","p_endminf_attack_01_start_x",
             "x_endminf_attack_01_start","p_fxbat_common_hit_02_long_name"}) CHECK(!find_effect(wide(name)));
    // Each feature only sees its own paths.
    CHECK(!find_path(Character,wide(std::string(weapons)+"wpn_sword_0021.prefab")) && !find_path(Weapon,u""));
    return 0;
}

int parts() {
    auto key=[](std::string_view renderer,std::string_view mesh) {
        const auto part=part_of(renderer,mesh);
        return part?part->key+'@'+std::to_string(part->lod):std::string("-");
    };
    CHECK(key("","S_actor_endminf_cloth_01_lod0")=="cloth_01@0" && key("","S_actor_endminfink_cloth_03_LOD2")=="cloth_03@2");
    CHECK(key("","S_actor_endminf_hairshadow_01_lod0")=="hairshadow_01@0" && key("","s_actor_endminf_hair_shadow_01")=="hairshadow_01@0");
    CHECK(key("","S_actor_endminf_eyeshadow_01")=="eyeshadow_01@0" && key("","S_actor_endminf_eyebrow_01")=="brow_01@0");
    CHECK(key("","S_actor_endminf_iris_l_01_lod0")=="iris_l_01@0" && key("body_mesh","weird")=="body_mesh@0");
    CHECK(key("SK_endminf_body","S_actor_endminf_shadowproxy")=="-" && key("a","b")=="-");
    std::vector<Source> sources;
    auto add=[&](std::string_view mesh,size_t slots) {sources.push_back({*part_in(mesh),slots});};
    add("s_actor_x_cloth_01_lod1",2);add("s_actor_x_cloth_01_lod0",2);add("s_actor_x_cloth_02_lod0",1);add("s_actor_x_face_01_lod0",1);
    auto pick=[&](std::string_view mesh,size_t slots) {return find_source(sources,*part_in(mesh),slots);};
    CHECK(pick("cloth_01_lod0",2)==size_t(1) && pick("cloth_02",1)==size_t(2));
    // Another number of slots, a part the source lacks, or a guess among several.
    CHECK(!pick("cloth_01",3) && !pick("hair_01",1) && !pick("cloth_04",1));
    // The only part of its kind may be numbered differently.
    CHECK(pick("face_02",1)==size_t(3) && !pick("face_02",2));
    return 0;
}

// Renderers with materials below a menu character or a prefab.
struct Thing : fake::Object {
    // The renderers of a root, or the materials of an array.
    std::vector<void *> list;
    fake::Object *mesh{};
    std::vector<void *> materials;
    Thing *display{};
    void *slots[3]{};         // helper of a display, whether it is ready
};
Thing *thing(Object o) {return static_cast<Thing *>(static_cast<fake::Object *>(o));}
Object object(fake::Object *o) {return o;}
std::vector<Object> found;
int loadStep;
unsigned disposed,collected,loads;
Thing prefab;

int menus() {
    auto &s=fx();
    auto &m=s.menu;
    int classes[4];
    auto array=[](std::vector<Object> items)->Object {auto *a=new Thing;a->list=std::move(items);return object(a);};
    static auto arrayOf=array;
    m.notes=&s.notes;
    m.scene.api=&s.api;
    m.scene.cachedPtr=fake::cachedPtr;
    m.scene.name.fn=[](Object o,const void *)->Object {return &static_cast<fake::Object *>(o)->name;};
    m.scene.gameObject.fn=m.scene.transform.fn=m.transform.fn=[](Object o,const void *)->Object {return o;};
    m.scene.length.fn=[](Object o,const void *) {return int32_t(thing(o)->list.size());};
    m.scene.valueAt.fn=[](Object o,int32_t i,const void *)->Object {return thing(o)->list[size_t(i)];};
    m.scene.classType=m.scene.typeObject=[](Object o)->Object {return o;};
    m.renderers.renderer=&classes[0];
    m.renderers.skinned=&classes[1];
    m.objectType=&classes[2];
    m.renderers.objectClass=[](Object o)->Object {return o==object(&prefab)?fx().menu.objectType:fx().menu.renderers.skinned;};
    m.renderers.children.fn=[](Object root,Object,bool,const void *)->Object {return root;};
    m.renderers.skinnedMesh.fn=[](Object r,const void *)->Object {return object(thing(r)->mesh);};
    m.renderers.materials.fn=[](Object r,const void *)->Object {return arrayOf(thing(r)->materials);};
    m.renderers.setMaterials.fn=[](Object r,Object a,const void *) {thing(r)->materials=thing(a)->list;};
    m.displays.klass=m.helpers.display=&classes[3];
    m.displays.findAll.fn=[](Object,int32_t,const void *)->Object {return arrayOf(found);};
    m.helpers.ancestor.fn=[](Object helper,Object,bool,const void *)->Object {return object(thing(helper)->display);};
    // The game puts back what it knew, then collects what it finds.
    m.helpers.collect.fn=[](Object helper,const void *) {++collected;fx().menu.collecting(helper);};
    m.helpers.ofDisplay=offsetof(Thing,slots);
    m.helpers.started=offsetof(Thing,slots)+sizeof(void *);
    m.keep=[](Object o,bool) {return fx().api.gchandle_new_weakref(o,false);};
    m.load.fn=[](Hash hash,Object,uint8_t,const void *) {++loads;return AssetHandle{int32_t(hash.value==targets[InkFemale].hash())};};
    m.error.fn=[](AssetHandle *,const void *) {return loadStep<0;};
    m.done.fn=[](AssetHandle *,const void *) {return loadStep>0;};
    m.get.fn=[](AssetHandle *h,const void *)->Object {return h->handleObject?object(&prefab):nullptr;};
    m.dispose.fn=[](AssetHandle *,const void *) {++disposed;};

    auto renderer=[&](std::string_view mesh,std::vector<Object> materials) {
        auto *r=new Thing;
        r->mesh=new fake::Object;
        r->mesh->name=wide(mesh);
        r->materials=std::move(materials);
        return r;
    };
    fake::Object plain[4],ink[4];
    prefab.list={object(renderer("S_actor_endminfink_cloth_01_lod0",{&ink[0],&ink[1]})),
                 object(renderer("S_actor_endminfink_face_01_lod0",{&ink[2]}))};
    auto *cloth=renderer("S_actor_endminf_cloth_01_lod0",{&plain[0],&plain[1]});
    auto *face=renderer("S_actor_endminf_face_01_lod0",{&plain[2]});
    auto *hair=renderer("S_actor_endminf_hair_01_lod0",{&plain[3]});
    Thing display,helper,other;
    display.name=u"chr_0003_endminf_uimodel(Clone)";
    other.name=u"chr_0004_pelica_uimodel(Clone)";
    display.slots[0]=object(&helper);
    helper.slots[1]=reinterpret_cast<void *>(1);
    helper.display=&display;
    helper.list={object(cloth),object(face),object(hair)};
    found={object(&other),object(&display)};
    const auto none=[](size_t){return false;};
    const auto yes=[](size_t){return true;};
    uint64_t now=1000;
    auto step=[&](bool on,Interface::Has has) {m.tick(on,now+=300,has);};
    auto original=[&] {return cloth->materials==std::vector<Object>{&plain[0],&plain[1]} && face->materials==std::vector<Object>{&plain[2]};};
    auto inked=[&] {return cloth->materials==std::vector<Object>{&ink[0],&ink[1]} && face->materials==std::vector<Object>{&ink[2]};};

    // Off: nothing is searched. Without the prefab nothing is loaded.
    step(false,yes);
    CHECK(!m.displays.searched);
    step(true,none);
    CHECK(m.displays.searched && !loads && original());
    // Until the prefab is there, the original stays.
    step(true,yes);
    CHECK(loads==1 && original() && !collected);
    loadStep=1;
    step(true,yes);
    CHECK(inked() && collected==1 && m.dressed.size()==2 && hair->materials.size()==1 && m.replaced==1);
    step(true,yes);step(true,yes);
    CHECK(collected==1 && loads==1);
    // Another character is not touched.
    Thing stranger;
    stranger.display=&other;
    stranger.list=helper.list;
    m.collecting(object(&stranger));
    CHECK(m.dressed.size()==2);
    // The game gave one renderer something else: that stays.
    face->materials={&plain[3]};
    step(false,yes);
    CHECK(cloth->materials==std::vector<Object>{&plain[0],&plain[1]} && face->materials==std::vector<Object>{&plain[3]});
    CHECK(m.dressed.empty() && disposed==1 && m.donors[0].state==Interface::Donor::None);
    face->materials={&plain[2]};

    // A display that awakes later, whose helper starts by itself.
    step(true,yes);
    found.clear();
    step(true,yes);
    CHECK(inked() && loads==2);
    // A failed load is final until the next reload.
    step(false,yes);
    CHECK(original());
    found={object(&display)};
    loadStep=-1;
    step(true,yes);
    step(true,yes);
    CHECK(original() && loads==3 && m.donors[0].state==Interface::Donor::Failed && disposed==3);
    m.retry();
    loadStep=0;
    step(true,yes);
    CHECK(loads==4);
    now+=40000;
    step(true,yes);
    CHECK(m.donors[0].state==Interface::Donor::Failed && disposed==4 && original());
    // Destroyed displays and renderers leave no handles behind.
    m.retry();
    loadStep=1;
    step(true,yes);
    CHECK(inked());
    for (fake::Object *o:std::initializer_list<fake::Object *>{&display,&helper,cloth,face,hair,&other}) o->native=nullptr;
    step(true,yes);
    CHECK(m.dressed.empty() && m.settled.empty() && m.displays.list.empty());
    step(false,yes);
    CHECK(fake::handles().empty());
    return 0;
}

int module() {
    auto &s=fx();
    fake::bind(s.api);
    s.api.string_new=[](const char *text)->Object {return new std::u16string(wide(text));};
    s.keep=[](Object,bool)->Weak {return 1;};
    s.started.fn=[](const void *) {return resourcesReady;};
    s.exists.fn=[](Hash hash,uint8_t category,const void *) {
        asked.push_back(hash.value);
        if (refuse) throw 1;
        return category==0 && hash.value!=targets[InkMale].hash();
    };
    s.loadPath=[](Object self,const void *)->Object {return self;};
    s.weaponPath=[](Object id,bool found,Object *path,const void *) {*path=id;return found;};
    s.store=[](Object,Object *at,Object value) {*at=value;++stores;};
    s.link.mainThread=GetCurrentThreadId();
    std::u16string female=wide(std::string(characters)+"chr_0003_endminf_postmodel.prefab"),
        male=wide(std::string(characters)+"chr_0002_endminm_postmodel.prefab"),
        sword=wide(std::string(weapons)+"wpn_sword_0021.prefab"),other=u"Assets/other.prefab";
    auto world=[&](std::u16string &path) {return load_path(&path,nullptr);};
    auto text=[](Object o) {return *static_cast<std::u16string *>(o);};

    // Off: the game's own object comes back and nothing is asked.
    CHECK(world(female)==&female && asked.empty());
    // Nothing requested, nothing to connect.
    std::ostringstream log;
    NativeOptions options;
    configure(options,log);
    CHECK(log.str().empty() && s.link.state==engine::Link::Idle);
    report(log);
    CHECK(log.str().empty());

    options.inkCharacter=true;
    configure(options,log);
    CHECK(s.link.state==engine::Link::Pending && log.str().find("weapon=off character=on")!=std::string::npos);
    // The answer stays open while the resource system starts.
    CHECK(world(female)==&female && asked.empty());
    resourcesReady=true;
    const auto ink=world(female);
    CHECK(ink!=&female && text(ink)==wide(targets[InkFemale].text()) && world(female)==ink && asked.size()==1);
    CHECK(world(other)==&other && load_path(nullptr,nullptr)==nullptr);
    // What the game does not have stays, and is asked for once.
    CHECK(world(male)==&male && world(male)==&male && asked.size()==2);
    // The weapon has a switch of its own.
    Object path{};
    CHECK(weapon_path(&sword,true,&path,nullptr) && path==&sword && !stores);
    options.inkWeapon=true;
    configure(options,log);
    CHECK(weapon_path(&sword,true,&path,nullptr) && text(path)==wide(targets[InkSword].text()) && stores==1);
    // A weapon that was not found is not looked at.
    CHECK(!weapon_path(&sword,false,&path,nullptr) && path==&sword && stores==1);
    s.store=nullptr;
    CHECK(weapon_path(&sword,true,&path,nullptr) && path!=&sword);
    // Both ways to an effect, each with the text of the game's own table.
    std::u16string trail=u"p_endminf_trail",hit=u"p_fxbat_endminf_attack_05_hit";
    static Object made;
    s.effectName=[](Object,Object,Object name,const void *)->Object {return name;};
    s.effectMade=[](Object,Object name,Object target,bool turn,camera::Vec3 offset,Object,Object,const void *) {
        made=name;
        return Effect{target,turn && offset.z==3?name:nullptr};
    };
    CHECK(effect_name(nullptr,nullptr,&hit,nullptr)==&hit);
    options.inkEffects=true;
    configure(options,log);
    CHECK(text(effect_name(nullptr,nullptr,&hit,nullptr))==u"p_fxbat_endminf_skin_ink_attack_05_hit");
    const auto effect=effect_made(nullptr,&trail,&other,true,{1,2,3},nullptr,nullptr,nullptr);
    CHECK(text(made)==u"p_fxbat_endminf_skin_ink_attack_trail" && effect.parts[0]==&other && effect.parts[1]==made);
    options.inkEffects=false;
    configure(options,log);
    // Another thread gets the original.
    s.link.mainThread=0;
    CHECK(world(female)==&female);
    s.link.mainThread=GetCurrentThreadId();

    s.link.state=engine::Link::Ready;
    s.installed=bit(Character);
    s.lacking[Weapon]="WeaponUtil";
    log.str({});
    report(log);
    CHECK(log.str().find("weapon=unavailable character=on effects=off hooks=1/2 targets=4/5 missing=WeaponUtil,chr_0002_endminmink_postmodel")!=std::string::npos);
    CHECK(log.str().find("this game has no chr_0002_endminmink_postmodel")!=std::string::npos);
    // A feature without its hook connects again on the next reload.
    configure(options,log);
    CHECK(s.link.state==engine::Link::Pending);
    options={};
    configure(options,log);
    CHECK(s.link.state==engine::Link::Idle && world(female)==&female);

    // A failing check is final and keeps the original.
    s.shelf={};
    refuse=true;
    options.inkCharacter=true;
    configure(options,log);
    CHECK(world(female)==&female && s.failures==1 && world(female)==&female && s.failures==1);
    return 0;
}
}

int main() {
    if (const int line=tables()) return line;
    if (const int line=parts()) return line;
    if (const int line=module()) return line;
    return menus();
}
