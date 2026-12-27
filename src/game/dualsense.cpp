#include "dualsense.h"
#include "il2cpp.h"
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include <ostream>

namespace ef::dualsense {
namespace {
constexpr int sony=0x054c,edge=0x0df2,dualSense=0x0ce6;
std::atomic<bool> ready{};
std::atomic<FindDriver> original{};
std::atomic<unsigned> native{},matched{},unmatched{},standard{};

int find_driver(int vendor,int product,void *exclusions,const void *method) {
    const auto find=original.load(std::memory_order_acquire);
    const auto driver=find(vendor,product,exclusions,method);
    if (vendor!=sony) return driver;
    if (product==dualSense) ++standard;
    if (product!=edge) return driver;
    if (driver) {
        ++native;
        return driver;
    }
    // FindDriverId inlines DualSenseDriver.Matches. Retry only this lookup,
    // leaving the real HID device and Sony's audio container ID untouched.
    const auto fallback=find(vendor,dualSense,exclusions,method);
    ++(fallback?matched:unmatched);
    return fallback;
}

FindDriver discover(const uid::UnityApi &api,HMODULE game,void *domain) {
    using namespace il2cpp;
    const auto imageName=reinterpret_cast<const char *(*)(Object)>(GetProcAddress(game,"il2cpp_image_get_name"));
    const auto fromType=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_from_type"));
    const auto enumBase=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_enum_basetype"));
    if (!imageName || !fromType || !enumBase) return nullptr;
    size_t count{};
    const auto assemblies=api.domain_get_assemblies(domain,&count);
    for (size_t i=0;assemblies && i<count;++i) {
        const auto image=api.assembly_get_image(assemblies[i]);
        const auto name=image?imageName(image):nullptr;
        if (!name || std::strcmp(name,"Rewired_Windows.dll")) continue;
        const auto klass=api.class_from_name(image,"Rewired.HID.Drivers","HIDDeviceDriver");
        // static DriverType FindDriverId(int, int, IList<...>)
        const auto method=find(api,klass,"FindDriverId",ValueType,{{Int32},{Int32},{GenericInst}},true);
        if (!method || !sharers(api,method,game).empty()) return nullptr;
        const auto result=fromType(api.method_get_return_type(method));
        const auto base=result?enumBase(result):nullptr;
        if (!base || api.type_get_type(base)!=Int32) return nullptr;
        return reinterpret_cast<FindDriver>(entry(method,game));
    }
    return nullptr;
}
}

bool install(const uid::UnityApi &api,HMODULE game,void *domain) {
    const auto target=discover(api,game,domain);
    return target && attach(target);
}

bool attach(FindDriver target) {
    auto address=reinterpret_cast<void *>(target);
    void *next{};
    if (MH_CreateHook(address,reinterpret_cast<void *>(&find_driver),&next)!=MH_OK) return false;
    original.store(reinterpret_cast<FindDriver>(next),std::memory_order_release);
    if (MH_EnableHook(address)==MH_OK) {ready=true;return true;}
    MH_RemoveHook(address);
    return false;
}

void report(std::ostream &log) {
    struct Snapshot {
        bool installed;
        unsigned direct,fallback,misses,ds5;
        bool operator==(const Snapshot &) const=default;
    };
    static Snapshot previous{};
    const Snapshot now{ready.load(),native.load(),matched.load(),unmatched.load(),standard.load()};
    if (now==previous) return;
    previous=now;
    log<<"DualSense Edge Rewired "<<(now.installed?"ready":"unavailable")<<" native="<<now.direct
       <<" fallback="<<now.fallback<<" unmatched="<<now.misses<<" ds5="<<now.ds5<<std::endl;
}
}
