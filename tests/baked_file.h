#pragma once
#include "motion/baked.h"
#include <array>
#include <cmath>
#include <string_view>

// Writes an .efmotion file into memory, as tools/migration does.
struct BakedFile {
    std::vector<std::byte> bytes;
    template<class T> BakedFile &put(T v) {
        const auto p=reinterpret_cast<const std::byte *>(&v);
        bytes.insert(bytes.end(),p,p+sizeof v);
        return *this;
    }
    BakedFile &name(std::string_view s) {
        put(uint8_t(s.size()));
        for (char c:s) put(c);
        return *this;
    }
    BakedFile &turn(ef::motion::Quat q) {
        float v[]={q.x,q.y,q.z,q.w};
        size_t largest=0;
        for (size_t i=1;i<4;++i) if (std::abs(v[i])>std::abs(v[largest])) largest=i;
        const float sign=v[largest]<0?-1.f:1.f;
        std::array<uint16_t,3> raw{};
        for (size_t i=0,k=0;i<4;++i) if (i!=largest) raw[k++]=uint16_t(std::lround((v[i]*sign/.70710678f+1)/2*32767));
        raw[0]|=uint16_t(largest>>1<<15);
        raw[1]|=uint16_t((largest&1)<<15);
        return put(raw);
    }
    BakedFile &head(uint32_t bodies,uint32_t views) {
        for (char c:std::string_view("EFMOTION")) put(c);
        return put(1u).put(bodies).put(views);
    }
    BakedFile &body(float from,float leg,double length,uint32_t flags,uint32_t samples,uint32_t bones,uint32_t faces) {
        return put(from).put(leg).put(length).put(flags).put(samples).put(bones).put(faces);
    }
    // A bone that keeps one pose.
    BakedFile &still(std::string_view n,ef::motion::Vec3 p,ef::motion::Quat q={0,0,0,1}) {return name(n).put(uint8_t(0)).turn(q).put(p);}
};
