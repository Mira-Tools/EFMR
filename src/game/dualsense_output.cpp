#include "dualsense_output.h"
#include "il2cpp.h"
#include <MinHook.h>
#include <atomic>
#include <cstring>
#include <ostream>

namespace ef::dualsense::output {
namespace {
static_assert(sizeof(Properties)==40 && sizeof(Report)==24);
using UsbPacket=std::array<uint8_t,64>;
WriteSync syncWrite{};
WriteAsync asyncWrite{};
ReadProperties properties{};
const void *propertiesMethod{};
std::atomic<unsigned> paddedSync{},paddedAsync{},failedSync{},seen{};
std::atomic<bool> installed{};

// DualSenseDriver probes USB support with the same report it uses for
// normal writes. A short first write makes it discard the whole extension.
bool prepare(void *device,Report &report,UsbPacket &packet) {
    if (!device || !report.data || report.size!=48 || report.capacity<48 || report.data[0]!=2) return false;
    const auto p=properties(device,propertiesMethod);
    if (p.vendor!=0x054c || p.product!=0x0df2) return false;
    ++seen;
    if (p.usagePage!=1 || p.usage!=5 || p.inputBytes!=64 || p.outputBytes!=64) return false;
    std::memcpy(packet.data(),report.data,48);
    report.data=packet.data();
    report.capacity=report.size=int(packet.size());
    return true;
}

bool write_sync(void *device,Report report,int timeout,const void *method) {
    UsbPacket packet{};
    const bool padded=prepare(device,report,packet);
    const bool ok=syncWrite(device,report,timeout,method);
    if (padded) {
        ++paddedSync;
        if (!ok) ++failedSync;
    }
    return ok;
}

void write_async(void *device,Report report,int timeout,const void *method) {
    // Rewired copies the payload into the queue's own NativeBuffer before
    // WriteAsync returns. Its worker never retains this pointer.
    UsbPacket packet{};
    if (prepare(device,report,packet)) ++paddedAsync;
    asyncWrite(device,report,timeout,method);
}
}

bool attach(WriteSync sync,WriteAsync async,ReadProperties get,const void *method) {
    if (!sync || !async || !get || !method) return false;
    const auto s=reinterpret_cast<void *>(sync),a=reinterpret_cast<void *>(async);
    void *nextSync{},*nextAsync{};
    if (MH_CreateHook(s,reinterpret_cast<void *>(write_sync),&nextSync)!=MH_OK) return false;
    if (MH_CreateHook(a,reinterpret_cast<void *>(write_async),&nextAsync)!=MH_OK) {
        MH_RemoveHook(s);
        return false;
    }
    syncWrite=reinterpret_cast<WriteSync>(nextSync);
    asyncWrite=reinterpret_cast<WriteAsync>(nextAsync);
    properties=get;
    propertiesMethod=method;
    if (MH_EnableHook(a)==MH_OK && MH_EnableHook(s)==MH_OK) {
        installed=true;
        return true;
    }
    MH_RemoveHook(a);
    MH_RemoveHook(s);
    return false;
}

bool install(const uid::UnityApi &api,HMODULE game,void *windows) {
    using namespace il2cpp;
    if (!windows) return false;
    const auto count=reinterpret_cast<size_t (*)(Object)>(GetProcAddress(game,"il2cpp_image_get_class_count"));
    const auto at=reinterpret_cast<Object (*)(Object,size_t)>(GetProcAddress(game,"il2cpp_image_get_class"));
    const auto interfaces=reinterpret_cast<Object (*)(Object,Object *)>(GetProcAddress(game,"il2cpp_class_get_interfaces"));
    const auto fromType=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_from_type"));
    const auto sizeOf=reinterpret_cast<int (*)(Object,uint32_t *)>(GetProcAddress(game,"il2cpp_class_value_size"));
    Fields f;
    if (!count || !at || !interfaces || !fromType || !sizeOf || !f.bind(game)) return false;
    // The implementation's name changes between builds. Follow the typed
    // InitArgs.hidDevice field to the concrete Windows HID writer.
    auto driver=api.class_from_name(windows,"Rewired.HID.Drivers","HIDDeviceDriver");
    auto factory=find(api,driver,"GetDriver",Class,{{ValueType},{Class}},true);
    if (!factory) return false;
    const auto args=fromType(api.method_get_param(factory,1));
    const auto field=args?f.class_get_field_from_name(args,"hidDevice"):nullptr;
    const auto iface=field?fromType(f.field_get_type(field)):nullptr;
    if (!iface) return false;
    Object writer{};
    for (size_t i=0,n=count(windows);i<n;++i) {
        auto klass=at(windows,i);
        if (!klass) continue;
        Object iter{};
        while (auto base=interfaces(klass,&iter)) {
            if (base!=iface) continue;
            if (writer) return false;
            writer=klass;
        }
    }
    if (!writer) return false;
    const auto sync=find(api,writer,"WriteSync",Boolean,{{ValueType},{Int32}});
    const auto async=find(api,writer,"WriteAsync",Void,{{ValueType},{Int32}});
    const auto get=find(api,writer,"get_properties",ValueType,{});
    if (!sync || !async || !get) return false;
    const auto report=fromType(api.method_get_param(sync,0));
    const auto props=fromType(api.method_get_return_type(get));
    uint32_t align{};
    if (!report || !props || report!=fromType(api.method_get_param(async,0)) ||
        sizeOf(report,&align)!=sizeof(Report) || sizeOf(props,&align)!=sizeof(Properties)) return false;
    // Unboxed value types have no object header.
    auto same=[&](const char *name,size_t offset) {
        const auto member=f.class_get_field_from_name(props,name);
        return member && f.field_get_offset(member)==2*sizeof(void *)+offset;
    };
    if (!same("vendorId",offsetof(Properties,vendor)) || !same("productId",offsetof(Properties,product)) ||
        !same("usagePage",offsetof(Properties,usagePage)) || !same("usage",offsetof(Properties,usage)) ||
        !same("maxInputReportLength",offsetof(Properties,inputBytes)) ||
        !same("maxOutputReportLength",offsetof(Properties,outputBytes))) return false;
    return attach(reinterpret_cast<WriteSync>(entry(sync,game)),reinterpret_cast<WriteAsync>(entry(async,game)),
                  reinterpret_cast<ReadProperties>(entry(get,game)),get);
}

void report(std::ostream &log) {
    struct Snapshot {
        bool ready;
        unsigned attempts,sync,async,failed;
        bool operator==(const Snapshot &) const=default;
    };
    static Snapshot previous{};
    static bool first=true;
    const Snapshot now{installed,seen,paddedSync,paddedAsync,failedSync};
    if (!first && previous==now) return;
    first=false;
    previous=now;
    log<<"DualSense Edge USB "<<(now.ready?"ready":"unavailable")<<" writes48="<<now.attempts
       <<" paddedSync="<<now.sync<<" paddedAsync="<<now.async<<" syncFailures="<<now.failed<<std::endl;
}
}
