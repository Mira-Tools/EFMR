#include "game/dualsense.h"
#include <MinHook.h>
#include <sstream>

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
}

int main() {
    if (MH_Initialize()!=MH_OK || !ef::dualsense::attach(lookup)) return 1;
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
    return MH_Uninitialize()==MH_OK?0:9;
}
