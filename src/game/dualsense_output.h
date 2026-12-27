#pragma once
#include "uid/unity.h"
#include <array>
#include <cstdint>
#include <iosfwd>

namespace ef::dualsense::output {
struct Properties {
    uint16_t vendor,product;
    void *name,*manufacturer;
    uint16_t usagePage,usage;
    int inputBytes,outputBytes,featureBytes;
};

struct Report {
    const uint8_t *data;
    int capacity,size,flags;
};
using WriteSync=bool (*)(void *,Report,int,const void *);
using WriteAsync=void (*)(void *,Report,int,const void *);
using ReadProperties=Properties (*)(void *,const void *);

bool attach(WriteSync sync,WriteAsync async,ReadProperties get,const void *method);
bool install(const uid::UnityApi &api,HMODULE game,void *windows);
void report(std::ostream &log);
}
