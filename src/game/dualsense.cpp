#include "dualsense.h"
#include "dualsense_output.h"
#include "il2cpp.h"
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include <ostream>
#include <string_view>

namespace ef::dualsense {
namespace {
constexpr int sony=0x054c,edge=0x0df2,dualSense=0x0ce6;
std::atomic<bool> ready{};
std::atomic<FindDriver> original{};
std::atomic<MatchesDevice> originalDevice{};
std::atomic<unsigned> native{},matched{},unmatched{},standard{};
std::atomic<Match> originalMatch{};
HardwareInfo info;
std::atomic<unsigned> mapNative{},mapRetries{},mapMatches{},copyFailures{};
std::atomic<int> lastPlatform{-1};

// Observe the result of the game's joystick selection. A driver lookup
// alone does not establish that the active joystick got an extension.
using Identify=int (*)(void *,void *,bool *,const void *);
std::atomic<Identify> originalIdentify{};
void *extensionField{},*indexField{};
std::atomic<int> padType{-1},touchIndex{-1};
std::atomic<bool> limited{},hasExtension{};

int observe(void *input,void *joystick,bool *unsupported,const void *method) {
    const int type=originalIdentify.load(std::memory_order_acquire)(input,joystick,unsupported,method);
    if (input && joystick && unsupported) {
        void *extension{};
        int index=-1;
        info.get(input,extensionField,&extension);
        info.get(input,indexField,&index);
        hasExtension=extension!=nullptr;
        touchIndex=index;
        limited=*unsupported;
        padType=type;
    }
    return type;
}

bool matches_device(int vendor,int product,const void *method) {
    const auto check=originalDevice.load(std::memory_order_acquire);
    return check(vendor,product,method) ||
        (vendor==sony && product==edge && check(vendor,dualSense,method));
}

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
    // FindDriverId can inline DualSenseDriver.Matches. Preserve its exclusions.
    const auto fallback=find(vendor,dualSense,exclusions,method);
    ++(fallback?matched:unmatched);
    return fallback;
}

std::u16string_view text(void *object,void *field) {
    void *value{};
    info.get(object,field,&value);
    if (!value) return {};
    return {info.chars(value),size_t(info.length(value))};
}

struct PidVid {uint16_t product,vendor;};

bool match_map(void *map,void *hardware,bool strict,bool isDefault,int *platform,
               int *variant,void **profile,const void *method) {
    const auto match=originalMatch.load(std::memory_order_acquire);
    auto tryMap=[&](void *hw) {return match(map,hw,strict,isDefault,platform,variant,profile,method);};
    const bool accepted=tryMap(hardware);
    if (!hardware || !map || text(map,info.key)!=u"sony_dualsense") return accepted;
    int vendor{},product{};
    PidVid pair{};
    info.get(hardware,info.vendor,&vendor);
    info.get(hardware,info.product,&product);
    info.get(hardware,info.pidVid,&pair);
    const bool byId=(vendor==sony && product==edge) || (pair.vendor==sony && pair.product==edge);
    const bool byName=text(hardware,info.productName)==u"DualSense Edge Wireless Controller";
    if (!byId && !(byName && (!vendor || vendor==sony) && !product && !pair.product && !pair.vendor))
        return accepted;
    if (accepted) {
        ++mapNative;
        if (platform) lastPlatform=*platform;
        return true;
    }

    // InternalDriver uses the two integer fields. WindowsUWP uses the
    // packed PidVid. Other sources can fall back to the product name.
    // Only the matching call sees this copy. Rewired owns the resulting
    // controller, the HID handle, and all input and output reports.
    auto copy=info.create(info.klass);
    void *exception{},*args[]={hardware};
    if (copy) info.invoke(info.copyCtor,copy,args,&exception);
    if (!copy || exception) {++copyFailures;return false;}
    vendor=sony;
    product=dualSense;
    pair={dualSense,sony};
    info.set(copy,info.vendor,&vendor);
    info.set(copy,info.product,&product);
    info.set(copy,info.pidVid,&pair);
    ++mapRetries;
    bool selected=tryMap(copy);
    if (!selected && byName) {
        for (const char *label:{"DualSense Wireless Controller","Wireless Controller"}) {
            const auto value=info.stringNew(label);
            if (!value) break;
            info.setObject(copy,info.productName,value);
            if (tryMap(copy)) {selected=true;break;}
        }
    }
    if (selected) {
        ++mapMatches;
        if (platform) lastPlatform=*platform;
    }
    return selected;
}

template<class Fn> bool enable(Fn target,Fn detour,std::atomic<Fn> &previous) {
    auto address=reinterpret_cast<void *>(target);
    void *next{};
    if (!address || MH_CreateHook(address,reinterpret_cast<void *>(detour),&next)!=MH_OK) return false;
    previous.store(reinterpret_cast<Fn>(next),std::memory_order_release);
    if (MH_EnableHook(address)==MH_OK) return true;
    MH_RemoveHook(address);
    previous.store(nullptr,std::memory_order_release);
    return false;
}

FindDriver discover(const uid::UnityApi &api,HMODULE game,void *windows) {
    using namespace il2cpp;
    const auto fromType=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_from_type"));
    const auto enumBase=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_enum_basetype"));
    if (!windows || !fromType || !enumBase) return nullptr;
    const auto klass=api.class_from_name(windows,"Rewired.HID.Drivers","HIDDeviceDriver");
    // static DriverType FindDriverId(int, int, IList<...>)
    const auto method=find(api,klass,"FindDriverId",ValueType,{{Int32},{Int32},{GenericInst}},true);
    if (!method || !sharers(api,method,game).empty()) return nullptr;
    const auto result=fromType(api.method_get_return_type(method));
    const auto base=result?enumBase(result):nullptr;
    if (!base || api.type_get_type(base)!=Int32) return nullptr;
    return reinterpret_cast<FindDriver>(entry(method,game));
}

MatchesDevice discover_device(const uid::UnityApi &api,HMODULE game,void *windows) {
    using namespace il2cpp;
    if (!windows) return nullptr;
    const auto klass=api.class_from_name(windows,"Rewired.HID.Drivers","DualSenseDriver");
    const auto method=find(api,klass,"Matches",Boolean,{{Int32},{Int32}},true);
    if (!method || !sharers(api,method,game).empty()) return nullptr;
    return reinterpret_cast<MatchesDevice>(entry(method,game));
}

Match discover_map(const uid::UnityApi &api,HMODULE game,void *core,HardwareInfo &hw) {
    using namespace il2cpp;
    Fields fields;
    if (!core || !fields.bind(game)) return nullptr;
    const auto fromType=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_from_type"));
    const auto sizeOf=reinterpret_cast<int (*)(Object,uint32_t *)>(GetProcAddress(game,"il2cpp_class_value_size"));
    const auto byRef=reinterpret_cast<bool (*)(Object)>(GetProcAddress(game,"il2cpp_type_is_byref"));
    hw.create=reinterpret_cast<decltype(hw.create)>(GetProcAddress(game,"il2cpp_object_new"));
    hw.invoke=api.runtime_invoke;
    hw.get=reinterpret_cast<decltype(hw.get)>(GetProcAddress(game,"il2cpp_field_get_value"));
    hw.set=reinterpret_cast<decltype(hw.set)>(GetProcAddress(game,"il2cpp_field_set_value"));
    hw.setObject=reinterpret_cast<decltype(hw.setObject)>(GetProcAddress(game,"il2cpp_field_set_value_object"));
    hw.stringNew=api.string_new;
    hw.length=api.string_length;
    hw.chars=api.string_chars;
    if (!fromType || !sizeOf || !byRef || !hw.create || !hw.get || !hw.set || !hw.setObject) return nullptr;

    const auto map=api.class_from_name(core,"Rewired.Data.Mapping","HardwareJoystickMap");
    hw.klass=api.class_from_name(core,"Rewired","BridgedControllerHWInfo");
    if (!map || !hw.klass) return nullptr;
    const auto method=find(api,map,"Matches",Boolean,{{Class},{Boolean},{Boolean},{ValueType},{Int32},{Class}});
    hw.copyCtor=find(api,hw.klass,".ctor",Void,{{Class}});
    if (!method || !hw.copyCtor || !sharers(api,method,game).empty() ||
        fromType(api.method_get_param(method,0))!=hw.klass ||
        fromType(api.method_get_param(hw.copyCtor,0))!=hw.klass) return nullptr;
    for (unsigned i=0;i<6;++i) if (byRef(api.method_get_param(method,i))!=(i>=3)) return nullptr;

    auto field=[&](Object klass,const char *name,int type) -> Object {
        auto f=fields.class_get_field_from_name(klass,name);
        return f && api.type_get_type(fields.field_get_type(f))==type?f:nullptr;
    };
    hw.key=field(map,"controllerKey",String);
    hw.vendor=field(hw.klass,"hw_vendorId",Int32);
    hw.product=field(hw.klass,"hw_productId",Int32);
    hw.pidVid=field(hw.klass,"hw_pidVid",ValueType);
    hw.productName=field(hw.klass,"hw_productName",String);
    if (!hw.key || !hw.vendor || !hw.product || !hw.pidVid || !hw.productName) return nullptr;
    const auto pair=fromType(fields.field_get_type(hw.pidVid));
    uint32_t alignment{};
    if (!pair || sizeOf(pair,&alignment)!=sizeof(PidVid)) return nullptr;
    constexpr int u16=7;
    const auto pid=field(pair,"productId",u16),vid=field(pair,"vendorId",u16);
    if (!pid || !vid || fields.field_get_offset(vid)!=fields.field_get_offset(pid)+sizeof(uint16_t)) return nullptr;
    return reinterpret_cast<Match>(entry(method,game));
}

void observe_selection(const uid::UnityApi &api,HMODULE game,void *image) {
    using namespace il2cpp;
    Fields fields;
    if (!image || !fields.bind(game)) return;
    const auto input=api.class_from_name(image,"Beyond.Input","InputManager");
    const auto method=find(api,input,"_GetControllerType",ValueType,{{Class},{Boolean}});
    const auto byRef=reinterpret_cast<bool (*)(Object)>(GetProcAddress(game,"il2cpp_type_is_byref"));
    if (!method || !byRef || !byRef(api.method_get_param(method,1)) || !sharers(api,method,game).empty()) return;
    extensionField=fields.class_get_field_from_name(input,"<gamepadDualShock4Extension>k__BackingField");
    indexField=fields.class_get_field_from_name(input,"m_touchPanelBtnIndex");
    if (!extensionField || !indexField || api.type_get_type(fields.field_get_type(extensionField))!=Class ||
        api.type_get_type(fields.field_get_type(indexField))!=Int32) return;
    enable(reinterpret_cast<Identify>(entry(method,game)),observe,originalIdentify);
}
}

bool install(const uid::UnityApi &api,HMODULE game,void *domain) {
    const auto imageName=reinterpret_cast<const char *(*)(void *)>(GetProcAddress(game,"il2cpp_image_get_name"));
    if (!imageName) return false;
    void *windows{},*core{},*input{};
    size_t count{};
    const auto assemblies=api.domain_get_assemblies(domain,&count);
    for (size_t i=0;assemblies && i<count;++i) {
        const auto image=api.assembly_get_image(assemblies[i]);
        const auto name=image?imageName(image):nullptr;
        if (!name) continue;
        if (!std::strcmp(name,"Rewired_Windows.dll")) windows=image;
        if (!std::strcmp(name,"Rewired_Core.dll")) core=image;
        if (!std::strcmp(name,"Input.Beyond.dll")) input=image;
    }
    HardwareInfo hw;
    const auto driver=discover(api,game,windows);
    const auto map=discover_map(api,game,core,hw);
    output::install(api,game,windows);
    if (!attach(driver,discover_device(api,game,windows),map,hw)) return false;
    observe_selection(api,game,input);
    return true;
}

bool attach(FindDriver driver,MatchesDevice device,Match map,const HardwareInfo &hw) {
    if (!driver || !map) return false;
    info=hw;
    if (!enable(map,match_map,originalMatch)) return false;
    if (!enable(driver,find_driver,original)) {
        MH_RemoveHook(reinterpret_cast<void *>(map));
        return false;
    }
    // An optimizer may omit the standalone predicate when every use was inlined.
    if (device) enable(device,matches_device,originalDevice);
    ready=true;
    return true;
}

void report(std::ostream &log) {
    output::report(log);
    struct Snapshot {
        bool installed;
        unsigned direct,fallback,misses,ds5;
        unsigned nativeMaps,retries,mapped,errors;
        int platform,type,index;
        bool extension,restricted;
        bool operator==(const Snapshot &) const=default;
    };
    static Snapshot previous{};
    const Snapshot now{ready.load(),native.load(),matched.load(),unmatched.load(),standard.load(),
                       mapNative.load(),mapRetries.load(),mapMatches.load(),copyFailures.load(),lastPlatform.load(),
                       padType.load(),touchIndex.load(),hasExtension.load(),limited.load()};
    if (now==previous) return;
    previous=now;
    log<<"DualSense Edge Rewired "<<(now.installed?"ready":"unavailable")<<" native="<<now.direct
       <<" fallback="<<now.fallback<<" unmatched="<<now.misses<<" ds5="<<now.ds5
       <<" nativeMaps="<<now.nativeMaps<<" mapRetries="<<now.retries<<" mapped="<<now.mapped
       <<" platform="<<now.platform<<" predicate="<<bool(originalDevice.load())<<" copyFailures="<<now.errors
       <<" observed="<<bool(originalIdentify.load())<<" type="<<now.type<<" extension="<<now.extension
       <<" touchIndex="<<now.index<<" limited="<<now.restricted<<std::endl;
}
}
