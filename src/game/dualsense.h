#pragma once
#include "uid/unity.h"
#include <iosfwd>

namespace ef::dualsense {
// Rewired selects a driver when the joystick is first enumerated.
bool install(const uid::UnityApi &api,HMODULE game,void *domain);
void report(std::ostream &log);

using FindDriver=int (*)(int vendor,int product,void *exclusions,const void *method);
using MatchesDevice=bool (*)(int vendor,int product,const void *method);

// HardwareJoystickMap.Matches dispatches to the map for the active input source.
using Match=bool (*)(void *map,void *hardware,bool strict,bool isDefault,int *platform,
                    int *variant,void **profile,const void *method);
struct HardwareInfo {
    using Object=void *;
    Object klass{},copyCtor{},vendor{},product{},pidVid{},productName{},key{};
    void *(*create)(void *){};
    void *(*invoke)(void *,void *,void **,void **){};
    void (*get)(void *,void *,void *){};
    void (*set)(void *,void *,void *){};
    void (*setObject)(void *,void *,void *){};
    void *(*stringNew)(const char *){};
    int32_t (*length)(void *){};
    const char16_t *(*chars)(void *){};
};
bool attach(FindDriver driver,MatchesDevice device,Match map,const HardwareInfo &info);
}
