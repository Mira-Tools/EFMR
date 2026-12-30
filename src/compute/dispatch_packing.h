#pragma once
#include "efmi/rules.h"
#include <algorithm>
#include <cstring>

namespace ef {
// Both scratch buffers and writable outputs are independent allocations.
// A 12-byte copy is exact even on the final record of a mapped view.
inline void copy_records(unsigned char *dst,u32 dstStride,const unsigned char *src,u32 srcStride,size_t count,bool paired) {
    // Paired vec3 records have an internal hole and trailing padding.
    // The descriptor still reports one record per pair.
    if (paired) {dstStride/=2;srcStride/=2;count*=2;}
    if (srcStride==12 && dstStride==16) {
        for (size_t i=0;i<count;++i) {
            std::memcpy(dst+16*i,src+12*i,12);
            std::memset(dst+16*i+12,0,4);
        }
        return;
    }
    if (srcStride==16 && dstStride==12) {
        for (size_t i=0;i<count;++i) std::memcpy(dst+12*i,src+16*i,12);
        return;
    }
    if (srcStride==dstStride) {
        if (count) std::memcpy(dst,src,count*srcStride);
        return;
    }
    const auto width=std::min(dstStride,srcStride);
    for (size_t i=0;i<count;++i) {
        std::memcpy(dst,src,width);
        if (dstStride>width) std::memset(dst+width,0,dstStride-width);
        dst+=dstStride;src+=srcStride;
    }
}
}
