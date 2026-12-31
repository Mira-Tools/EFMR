#include "fake_engine.h"
#include "game/ink_look.cpp"
#include <iostream>
#include <sstream>

using namespace ef;
using namespace ef::ink;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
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
    // Each feature only sees its own paths.
    CHECK(!find_path(Character,wide(std::string(weapons)+"wpn_sword_0021.prefab")) && !find_path(Weapon,u""));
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
    CHECK(ink!=&female && text(ink)==wide(targets[InkFemale].path()) && world(female)==ink && asked.size()==1);
    CHECK(world(other)==&other && load_path(nullptr,nullptr)==nullptr);
    // What the game does not have stays, and is asked for once.
    CHECK(world(male)==&male && world(male)==&male && asked.size()==2);
    // The weapon has a switch of its own.
    Object path{};
    CHECK(weapon_path(&sword,true,&path,nullptr) && path==&sword && !stores);
    options.inkWeapon=true;
    configure(options,log);
    CHECK(weapon_path(&sword,true,&path,nullptr) && text(path)==wide(targets[InkSword].path()) && stores==1);
    // A weapon that was not found is not looked at.
    CHECK(!weapon_path(&sword,false,&path,nullptr) && path==&sword && stores==1);
    s.store=nullptr;
    CHECK(weapon_path(&sword,true,&path,nullptr) && path!=&sword);
    // Another thread gets the original.
    s.link.mainThread=0;
    CHECK(world(female)==&female);
    s.link.mainThread=GetCurrentThreadId();

    s.link.state=engine::Link::Ready;
    s.installed=bit(Character);
    s.lacking[Weapon]="WeaponUtil";
    log.str({});
    report(log);
    CHECK(log.str().find("weapon=unavailable character=on hooks=1/2 targets=2/3 missing=WeaponUtil,chr_0002_endminmink_postmodel")!=std::string::npos);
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
    return module();
}
