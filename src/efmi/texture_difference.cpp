#include "texture_difference.h"
#include "image_file.h"
#include <array>
#include <cmath>
#include <cstring>
#define BCDEC_STATIC
#define BCDEC_BC4BC5_PRECISE
#define BCDEC_IMPLEMENTATION
#include "../../vendor/bcdec/bcdec.h"

namespace ef {
namespace {
using Color=std::array<float,4>;
struct Format {
    u32 stride{};
    bool block{},srgb{};
    size_t bytes(u32 width,u32 height) const {
        return block?size_t((width+3)/4)*((height+3)/4)*stride:size_t(width)*height*stride;
    }
};
Format describe(u32 dxgi) {
    switch (dxgi) {
    case 2:return {16};
    case 10:return {8};
    case 24:case 26:case 28:case 41:case 87:case 88:return {4};
    case 29:case 91:case 93:return {4,false,true};
    case 49:case 56:return {2};
    case 61:case 65:return {1};
    case 71:case 80:case 81:return {8,true};
    case 72:return {8,true,true};
    case 74:case 77:case 83:case 84:case 95:case 96:case 98:return {16,true};
    case 75:case 78:case 99:return {16,true,true};
    default:return {};
    }
}
float linear(unsigned char b) {
    static const auto table=[] {
        std::array<float,256> result;
        for (size_t i=0;i<result.size();++i) {
            const auto x=i/255.f;
            result[i]=x<=0.04045f?x/12.92f:std::pow((x+.055f)/1.055f,2.4f);
        }
        return result;
    }();
    return table[b];
}
float half(uint16_t bits) {
    const int exponent=(bits>>10)&31;
    const float mantissa=float(bits&1023);
    if (exponent==31) return NAN;
    const float value=std::ldexp(exponent?1024.f+mantissa:mantissa,exponent?exponent-25:-24);
    return (bits&0x8000)?-value:value;
}

// Only the texels under the 9 by 8 sample grid are needed. Cache the
// current decoded block, without allocating a full uncompressed image.
struct Sampler {
    const unsigned char *data;
    u32 width,height,dxgi;
    Format format;
    size_t cached=SIZE_MAX;
    alignas(8) unsigned char rgba[64];
    float channels[48];
    bool valid=true;

    Color texel(u32 x,u32 y) {
        const unsigned char *pixel;
        if (format.block) {
            const auto index=size_t(y/4)*((width+3)/4)+x/4;
            if (index!=cached) {
                cached=index;
                const auto *src=data+index*format.stride;
                switch (dxgi) {
                case 71:case 72:bcdec_bc1(src,rgba,16);break;
                case 74:case 75:bcdec_bc2(src,rgba,16);break;
                case 77:case 78:bcdec_bc3(src,rgba,16);break;
                case 80:case 81:bcdec_bc4_float(src,channels,4,dxgi==81);break;
                case 83:case 84:bcdec_bc5_float(src,channels,8,dxgi==84);break;
                case 95:case 96:bcdec_bc6h_float(src,channels,12,dxgi==96);break;
                case 98:case 99:
                    if (!src[0]) valid=false; // BC7 needs a mode bit.
                    bcdec_bc7(src,rgba,16);
                    break;
                }
            }
            const auto i=(y%4)*4+x%4;
            if (dxgi==80 || dxgi==81) return {channels[i],0,0,1};
            if (dxgi==83 || dxgi==84) return {channels[2*i],channels[2*i+1],0,1};
            if (dxgi==95 || dxgi==96) return {channels[3*i],channels[3*i+1],channels[3*i+2],1};
            pixel=rgba+4*i;
        } else {
            pixel=data+(size_t(y)*width+x)*format.stride;
            switch (dxgi) {
            case 2:case 41: {
                Color out{0,0,0,1};
                std::memcpy(out.data(),pixel,format.stride);
                return out;
            }
            case 10: {
                uint16_t p[4];std::memcpy(p,pixel,sizeof(p));
                return {half(p[0]),half(p[1]),half(p[2]),half(p[3])};
            }
            case 24: {
                u32 p;std::memcpy(&p,pixel,sizeof(p));
                return {(p&1023)/1023.f,((p>>10)&1023)/1023.f,((p>>20)&1023)/1023.f,(p>>30)/3.f};
            }
            case 26: {
                u32 p;std::memcpy(&p,pixel,sizeof(p));
                // Each unsigned channel uses the same exponent as binary16.
                return {half((p&2047)<<4),half(((p>>11)&2047)<<4),half((p>>22)<<5),1};
            }
            case 49:return {pixel[0]/255.f,pixel[1]/255.f,0,1};
            case 56:return {(pixel[0]+256u*pixel[1])/65535.f,0,0,1};
            case 61:return {pixel[0]/255.f,0,0,1};
            case 65:return {0,0,0,pixel[0]/255.f};
            }
        }
        const bool bgra=dxgi==87 || dxgi==88 || dxgi==91 || dxgi==93;
        auto rgb=[&](int i){return format.srgb?linear(pixel[i]):pixel[i]/255.f;};
        return {rgb(bgra?2:0),rgb(1),rgb(bgra?0:2),dxgi==88 || dxgi==93?1.f:pixel[3]/255.f};
    }

    Color sample(float u,float v) {
        // Linear clamp with eight fractional bits in the interpolation weights.
        const auto axis=[](float uv,u32 size) {
            const float p=std::clamp(uv*size-.5f,0.f,float(size-1));
            const auto a=u32(p);
            struct Coord {u32 low,high;float weight;};
            return Coord{a,std::min(a+1,size-1),std::round((p-a)*256)/256.f};
        };
        const auto x=axis(u,width),y=axis(v,height);
        auto a=texel(x.low,y.low),b=texel(x.high,y.low),c=texel(x.low,y.high),d=texel(x.high,y.high);
        for (int i=0;i<4;++i) {
            const auto top=a[i]+(b[i]-a[i])*x.weight;
            const auto bottom=c[i]+(d[i]-c[i])*x.weight;
            a[i]=top+(bottom-top)*y.weight;
            if (!std::isfinite(a[i])) valid=false;
        }
        return a;
    }
};
}

std::optional<uint64_t> texture_difference(std::span<const unsigned char> level,u32 dxgi,u32 width,u32 height) {
    const auto format=describe(dxgi);
    if (!format.stride || !width || !height || width>16384 || height>16384 ||
        level.size()!=format.bytes(width,height)) return {};
    Sampler image{level.data(),width,height,dxgi,format};
    uint64_t bits=0;
    for (int y=0;y<8;++y) {
        float previous=0;
        for (int x=0;x<9;++x) {
            auto c=image.sample((x+.5f)/9,(y+.5f)/8);
            const float luminance=(c[0]+c[1])+(c[2]+c[3]);
            if (x && previous>luminance) bits|=uint64_t{1}<<(y*8+x-1);
            previous=luminance;
        }
    }
    // On a flat image XXMI encodes the centre RGBA in four 16-bit fields.
    if (!bits) for (auto c:image.sample(.5f,.5f)) {
        if (!image.valid) return {};
        const auto n=u32(std::clamp(c,0.f,1.f)*16+.5f);
        bits=(bits<<16)|((1u<<n)-1);
    }
    if (!image.valid) return {};
    return bits;
}

std::optional<uint64_t> file_difference(const std::filesystem::path &file,unsigned viewFormat) {
    ImageFile info;
    Bytes pixels;
    constexpr size_t limit=64ull<<20;
    if (!open_image(file,info,[&](size_t bytes) {
            if (bytes<=limit) pixels.resize(bytes);
            return std::span(pixels);
        })) return {};
    const u32 format=viewFormat?viewFormat:info.dxgi;
    const auto type=describe(format);
    if (!type.stride || difference_pair(format)!=difference_pair(info.dxgi)) return {};
    if (info.dds) {
        const auto mip=difference_level(info.width,info.height,info.mips);
        size_t skip=0;
        for (u32 i=0;i<mip;++i) {
            skip+=type.bytes(info.width,info.height);
            info.width>>=1;info.height>>=1;
        }
        const auto size=type.bytes(info.width,info.height);
        if (size>limit || _fseeki64(info.dds.get(),skip,SEEK_CUR)) return {};
        pixels.resize(size);
        if (std::fread(pixels.data(),1,size,info.dds.get())!=size) return {};
    }
    return texture_difference(pixels,format,info.width,info.height);
}
} // namespace ef
