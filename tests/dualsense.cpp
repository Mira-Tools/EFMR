#include "game/dualsense.h"
#include <MinHook.h>
#include <cstring>
#include <sstream>
#include <string_view>

namespace {
int seen[4]{},calls{},info;
bool excluded{},supported{};

__declspec(noinline) int lookup(int vendor,int product,void *exclusions,const void *method) {
    if (exclusions!=&excluded || method!=&info || calls>=4) return -1;
    seen[calls++]=product;
    if (vendor!=0x054c) return 0;
    if (product==0x0df2 && supported) return 7;
    if (product==0x0ce6 && !excluded) return 2;
    return product==0x09cc?1:0;
}

int select(int vendor,int product) {
    calls=0;
    ef::dualsense::FindDriver volatile find=lookup;
    return find(vendor,product,&excluded,&info);
}

__declspec(noinline) bool matches_device(int vendor,int product,const void *method) {
    return method==&info && vendor==0x054c && product==0x0ce6;
}

// The two profiles in Sony DualSense use different representations of
// the product ID. Both validate all three element counts.
enum Source {Internal=36,Uwp=6,NameOnly=1};
struct Device {
    int vendor=0x054c,product=0x0df2;
    uint32_t pair=0x054c0df2;
    int axes=6,buttons=15,hats=1;
    std::u16string_view label=u"DualSense Edge Wireless Controller";
    bool operator==(const Device &) const=default;
};
struct Map {
    std::u16string_view key=u"sony_dualsense";
    Source source=Internal;
    bool supportsEdge{};
};
int vendor,product,pair,label,key;
Device copy;
bool failCopy{};
int copies{};

ef::dualsense::HardwareInfo api() {
    ef::dualsense::HardwareInfo hw;
    hw.vendor=&vendor;
    hw.product=&product;
    hw.pidVid=&pair;
    hw.productName=&label;
    hw.key=&key;
    hw.create=[](void *) -> void * {++copies;return &copy;};
    hw.invoke=[](void *,void *dst,void **args,void **error) -> void * {
        if (failCopy) *error=&info;
        else *static_cast<Device *>(dst)=*static_cast<Device *>(args[0]);
        return nullptr;
    };
    hw.get=[](void *object,void *field,void *out) {
        if (field==&key) {*static_cast<void **>(out)=&static_cast<Map *>(object)->key;return;}
        auto &d=*static_cast<Device *>(object);
        if (field==&vendor) *static_cast<int *>(out)=d.vendor;
        if (field==&product) *static_cast<int *>(out)=d.product;
        if (field==&pair) std::memcpy(out,&d.pair,sizeof(d.pair));
        if (field==&label) *static_cast<void **>(out)=&d.label;
    };
    hw.set=[](void *object,void *field,void *value) {
        auto &d=*static_cast<Device *>(object);
        if (field==&vendor) d.vendor=*static_cast<int *>(value);
        if (field==&product) d.product=*static_cast<int *>(value);
        if (field==&pair) std::memcpy(&d.pair,value,sizeof(d.pair));
    };
    hw.setObject=[](void *object,void *,void *value) {
        static_cast<Device *>(object)->label=*static_cast<std::u16string_view *>(value);
    };
    hw.stringNew=[](const char *s) -> void * {
        static std::u16string_view full=u"DualSense Wireless Controller",shortName=u"Wireless Controller";
        return !std::strcmp(s,"DualSense Wireless Controller")?&full:&shortName;
    };
    hw.chars=[](void *s) {return static_cast<std::u16string_view *>(s)->data();};
    hw.length=[](void *s) {return int32_t(static_cast<std::u16string_view *>(s)->size());};
    return hw;
}

__declspec(noinline) bool matches(void *map,void *hardware,bool strict,bool isDefault,
                                 int *platform,int *variant,void **profile,const void *method) {
    auto &m=*static_cast<Map *>(map);
    auto &d=*static_cast<Device *>(hardware);
    if (method!=&info || isDefault || d.axes!=6 || d.buttons!=15 || d.hats!=1) return false;
    if (m.source==NameOnly) {
        if (strict || d.label!=u"Wireless Controller") return false;
    } else if (m.source==Uwp) {
        if (!strict || d.pair!=0x054c0ce6) return false;
    } else if (!strict || d.vendor!=0x054c ||
               (d.product!=0x0ce6 && !(m.supportsEdge && d.product==0x0df2))) return false;
    *platform=m.source;
    *variant=7;
    *profile=map;
    return true;
}

int mappings() {
    Map map;
    Device d;
    auto check=[&](Source which,bool expected,int expectedCopies) {
        ef::dualsense::Match volatile match=matches;
        map.source=which;
        const auto before=d;
        void *profile{};
        int platform=-1,variant=-1;
        copies=0;
        const auto ok=match(&map,&d,which!=NameOnly,false,&platform,&variant,&profile,&info);
        return ok==expected && copies==expectedCopies && d==before &&
               (!ok || (platform==which && variant==7 && profile==&map));
    };
    // A successful driver lookup alone left the internal map unmatched.
    if (!check(Internal,true,1)) return 10;
    d.vendor=d.product=0;
    if (!check(Uwp,true,1)) return 11;
    d.pair=0;
    if (!check(NameOnly,true,1)) return 12;
    d={};
    d.buttons=768;
    if (!check(Internal,false,1)) return 13;
    d={};
    map.supportsEdge=true;
    if (!check(Internal,true,0)) return 14;
    map.supportsEdge=false;
    map.key=u"unrelated";
    if (!check(Internal,false,0)) return 15;
    map.key=u"sony_dualsense";
    d={0x054c,0x0ce6,0x054c0ce6};
    if (!check(Internal,true,0)) return 16;
    d={0x5678,0x0df2,0x56780df2};
    if (!check(Internal,false,0)) return 17;
    d={};
    failCopy=true;
    if (!check(Internal,false,1)) return 18;
    return 0;
}
}

int main() {
    if (MH_Initialize()!=MH_OK || !ef::dualsense::attach(lookup,matches_device,matches,api())) return 1;
    if (select(0x054c,0x0df2)!=2 || calls!=2 || seen[0]!=0x0df2 || seen[1]!=0x0ce6) return 2;
    if (select(0x054c,0x0ce6)!=2 || calls!=1 || seen[0]!=0x0ce6) return 3;
    if (select(0x054c,0x09cc)!=1 || calls!=1) return 4;
    if (select(0x1234,0x0df2)!=0 || calls!=1) return 5;
    excluded=true;
    if (select(0x054c,0x0df2)!=0 || calls!=2) return 6;
    excluded=false;
    supported=true;
    if (select(0x054c,0x0df2)!=7 || calls!=1) return 7;
    std::ostringstream log;
    ef::dualsense::report(log);
    if (log.str().find("native=1 fallback=1 unmatched=1 ds5=1")==std::string::npos) return 8;
    ef::dualsense::MatchesDevice volatile predicate=matches_device;
    if (!predicate(0x054c,0x0df2,&info) || predicate(0x1234,0x0df2,&info)) return 19;
    if (const auto result=mappings()) return result;
    return MH_Uninitialize()==MH_OK?0:9;
}
