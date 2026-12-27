#include "game/dualsense_output.h"
#include <MinHook.h>
#include <algorithm>
#include <array>
#include <cstring>

namespace {
using namespace ef::dualsense::output;
int methodId,propertiesId;
std::array<uint8_t,64> written;
int sent;
bool forceFailure;

__declspec(noinline) Properties properties(void *self,const void *method) {
    return method==&propertiesId?*static_cast<Properties *>(self):Properties{};
}

__declspec(noinline) bool write(void *self,Report report,int timeout,const void *method) {
    if (method!=&methodId || timeout!=1000 || report.flags!=5 || !report.data ||
        report.size>report.capacity || report.size>64) return false;
    sent=report.size;
    std::memcpy(written.data(),report.data,report.size);
    return !forceFailure && report.size==static_cast<Properties *>(self)->outputBytes;
}

__declspec(noinline) void queue(void *,Report report,int timeout,const void *method) {
    if (method==&methodId && timeout==1000 && report.flags==5 && report.size<=report.capacity && report.size<=64) {
        sent=report.size;
        std::memcpy(written.data(),report.data,report.size);
    }
}
}

int main() {
    if (MH_Initialize()!=MH_OK || !attach(write,queue,properties,&propertiesId)) return 1;
    WriteSync volatile sync=write;
    WriteAsync volatile async=queue;
    Properties edge{0x054c,0x0df2,nullptr,nullptr,1,5,64,64,64};
    std::array<uint8_t,64> source;
    source.fill(0x98);
    source[0]=2;
    const auto original=source;
    Report report{source.data(),48,48,5};
    auto padded=[&] {
        return sent==64 && !std::memcmp(original.data(),written.data(),48) &&
               std::all_of(written.begin()+48,written.end(),[](uint8_t b){return b==0;}) && source==original;
    };
    if (!sync(&edge,report,1000,&methodId) || !padded()) return 2;
    written.fill(0xff);
    sent=0;
    async(&edge,report,1000,&methodId);
    if (!padded()) return 3;
    forceFailure=true;
    if (sync(&edge,report,1000,&methodId)) return 4;
    forceFailure=false;
    auto standard=edge;
    standard.product=0x0ce6;
    standard.outputBytes=48;
    if (!sync(&standard,report,1000,&methodId) || sent!=48) return 5;
    auto other=edge;
    other.usagePage=12;
    other.usage=1;
    if (sync(&other,report,1000,&methodId) || sent!=48) return 6;
    if (!sync(&edge,{source.data(),64,64,5},1000,&methodId) || written!=original) return 7;
    source[0]=0x31;
    if (sync(&edge,report,1000,&methodId) || sent!=48) return 8;
    return MH_Uninitialize()==MH_OK?0:9;
}
