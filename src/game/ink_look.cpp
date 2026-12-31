#include "ink_look.h"
#include "engine_link.h"
#include "ink_table.h"
#include "script/options.h"
#include <MinHook.h>
#include <array>
#include <ostream>

namespace ef::ink {
namespace {
using namespace il2cpp;
using engine::Binder;
using engine::Call;
// Beyond.Resource.StringPathHash, eight bytes by value.
struct Hash {int64_t value;};
constexpr uint8_t mainCategory=0;

using LoadPath=Object (*)(Object,const void *);
using WeaponPath=bool (*)(Object,bool,Object *,const void *);

struct Fx {
    uid::UnityApi api;
    Fields fields;
    engine::Link link;
    engine::Notes notes;
    Weak (*keep)(Object,bool){};
    // Stores a reference where the collector has to notice it.
    void (*store)(Object,Object *,Object){};
    Call<bool()> started;
    Call<bool(Hash,uint8_t)> exists;
    // Originals, each stored before its hook is enabled.
    std::atomic<LoadPath> loadPath{};
    std::atomic<WeaponPath> weaponPath{};
    // Features that are switched on, and those whose hooks are in place.
    std::atomic<unsigned> wanted{},installed{};
    // Written by the connecting thread before it publishes the state.
    std::array<std::string,FeatureCount> lacking;
    // Main thread only.
    Shelf shelf;
    std::array<Object,TargetCount> paths{};
    // Report.
    std::array<std::atomic<uint8_t>,TargetCount> shown{};
    std::array<std::atomic<uint64_t>,FeatureCount> replaced{};
    std::atomic<uint64_t> failures{};
    // Render thread only.
    struct Snapshot {
        int state{};
        unsigned wanted{},installed{};
        std::array<uint8_t,TargetCount> shown{};
        std::array<uint64_t,FeatureCount> replaced{};
        uint64_t failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;
};
// The loader pins the runtime for the process lifetime: never destroyed.
Fx &fx() {static auto *s=new Fx;return *s;}

bool on(const Fx &s,Feature f) {
    return s.wanted.load(std::memory_order_relaxed)&bit(f) && s.link.on_main();
}

bool has(Fx &s,size_t target) {
    const auto before=s.shelf.state(target);
    bool present=false;
    try {
        present=s.shelf.has(target,[&]{return s.started();},[&](int64_t hash){return s.exists({hash},mainCategory);});
    } catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
    if (const auto state=s.shelf.state(target);state!=before) {
        s.shown[target].store(state,std::memory_order_relaxed);
        if (state==Shelf::Missing) s.notes.add("Ink appearance: this game has no "+std::string(targets[target].name)+", keeping the original");
    }
    return present;
}

// The path to hand to the game in place of `path`. One managed string per
// target serves every request.
Object swapped(Fx &s,Feature feature,Object path) noexcept {
    if (!path || !on(s,feature)) return path;
    try {
        const auto length=s.api.string_length(path);
        if (length<=0) return path;
        const auto target=find_path(feature,{s.api.string_chars(path),size_t(length)});
        if (!target || !has(s,*target)) return path;
        auto &text=s.paths[*target];
        if (!text) {
            const auto made=s.api.string_new(targets[*target].path().c_str());
            if (!made || !s.keep(made,false)) return path;
            text=made;
        }
        s.replaced[feature].fetch_add(1,std::memory_order_relaxed);
        return text;
    } catch (...) {
        s.failures.fetch_add(1,std::memory_order_relaxed);
        return path;
    }
}

// Hooks. The original always runs first and its result decides.
Object load_path(Object self,const void *method) {
    auto &s=fx();
    return swapped(s,Character,s.loadPath.load(std::memory_order_acquire)(self,method));
}
bool weapon_path(Object id,bool refined,Object *path,const void *method) {
    auto &s=fx();
    const bool found=s.weaponPath.load(std::memory_order_acquire)(id,refined,path,method);
    if (found && path)
        if (const auto next=swapped(s,Weapon,*path);next!=*path) {
            if (s.store) s.store(nullptr,path,next);
            else *path=next;
        }
    return found;
}

template<class F> bool hook(Object method,HMODULE game,F detour,std::atomic<F> &original) {
    const auto target=entry(method,game);
    void *next{};
    if (!target || MH_CreateHook(target,reinterpret_cast<void *>(detour),&next)!=MH_OK) return false;
    original.store(reinterpret_cast<F>(next),std::memory_order_release);
    if (MH_EnableHook(target)==MH_OK) return true;
    MH_RemoveHook(target);
    original.store(nullptr,std::memory_order_release);
    return false;
}

// Each feature stands on its own. One that is switched on later connects
// again for its hooks.
bool discover(Binder &b) {
    auto &s=fx();
    const auto wanted=s.wanted.load();
    auto installed=s.installed.load();
    std::string shared;
    b.missing=&shared;
    const auto resources=b.type("Beyond.Resource","ResourceManager");
    b.exported(s.keep,"il2cpp_gchandle_new");
    b.call(s.started,resources,"IsInitialized",Boolean,{},true);
    b.call(s.exists,resources,"CheckExists",Boolean,{{ValueType},{ValueType}},true);
    auto connect=[&](Feature f,auto install) {
        if (!(wanted&bit(f)) || installed&bit(f)) return;
        auto &lacking=s.lacking[f]=shared;
        b.missing=&lacking;
        install(lacking);
        if (lacking.empty()) installed|=bit(f);
    };
    connect(Character,[&](std::string &lacking) {
        Call<Object(Object)> path;
        if (b.call(path,b.type("Beyond.Gameplay.View","ModelData"),"get_loadPath",String,{}) && lacking.empty() &&
            !hook<LoadPath>(path.info,b.game,&load_path,s.loadPath)) b.lack("get_loadPath hook");
    });
    connect(Weapon,[&](std::string &lacking) {
        s.store=reinterpret_cast<decltype(s.store)>(GetProcAddress(b.game,"il2cpp_gc_wbarrier_set_field"));
        Call<bool(Object,bool,Object *)> path;
        if (b.call(path,b.type("Beyond.Gameplay","WeaponUtil"),"TryGetWeaponModelByTemplateId",Boolean,{{String},{Boolean},{String}},true) &&
            lacking.empty() && !hook<WeaponPath>(path.info,b.game,&weapon_path,s.weaponPath)) b.lack("TryGetWeaponModelByTemplateId hook");
    });
    s.installed.store(installed);
    return wanted&installed;
}
}

void configure(const NativeOptions &options,std::ostream &log) {
    auto &s=fx();
    const unsigned wanted=(options.inkWeapon?bit(Weapon):0)|(options.inkCharacter?bit(Character):0);
    const auto before=s.wanted.exchange(wanted);
    if (!before && !wanted) return;
    if (wanted!=before) {
        log<<"Ink appearance requested";
        for (unsigned f=0;f<FeatureCount;++f) log<<' '<<featureNames[f]<<'='<<(wanted>>f&1?"on":"off");
        log<<". Loaded characters and weapons change with the next map or squad\n";
    }
    s.link.request(wanted!=0);
    // The hooks of a feature stay once they are in place and let everything
    // through while it is off.
    if (s.link.ready() && wanted&~s.installed.load()) s.link.again();
}

void on_frame() {
    auto &s=fx();
    s.link.on_frame(s.api,s.fields,&discover);
}

void report(std::ostream &log) {
    auto &s=fx();
    s.notes.write(log);
    Fx::Snapshot now{s.link.state.load(),s.wanted.load(),s.installed.load(),{},{},s.failures.load()};
    for (size_t i=0;i<TargetCount;++i) now.shown[i]=s.shown[i].load();
    for (unsigned f=0;f<FeatureCount;++f) now.replaced[f]=s.replaced[f].load();
    if (now==s.reported) return;
    s.reported=now;
    const bool settled=s.link.settled();
    log<<"Ink appearance: "<<engine::label(now.state);
    unsigned hooks=0,features=0,present=0,asked=0;
    std::string missing;
    auto lack=[&](const std::string &item) {missing+=(missing.empty()?"":",")+item;};
    for (unsigned f=0;f<FeatureCount;++f) {
        const bool wanted=now.wanted>>f&1,ready=now.installed>>f&1;
        features+=wanted;
        hooks+=wanted && ready;
        log<<' '<<featureNames[f]<<'='<<(!wanted?"off":ready || !settled?"on":"unavailable");
        if (wanted && !ready && settled) lack(s.lacking[f].empty()?s.link.missing:s.lacking[f]);
    }
    for (size_t i=0;i<TargetCount;++i) {
        asked+=now.shown[i]!=Shelf::Unknown;
        present+=now.shown[i]==Shelf::Present;
        if (now.shown[i]==Shelf::Missing) lack(std::string(targets[i].name));
    }
    log<<" hooks="<<hooks<<'/'<<features<<" targets="<<present<<'/'<<asked<<" missing="<<(missing.empty()?"-":missing)<<" replaced";
    for (unsigned f=0;f<FeatureCount;++f) log<<' '<<featureNames[f]<<'='<<now.replaced[f];
    log<<" failures="<<now.failures<<std::endl;
}
}
