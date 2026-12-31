#pragma once
#include "compute/kernels.h"
#include "vulkan/resources/images.h"
#include <cstring>
#include <fstream>
#include <iostream>
#include <windows.h>

namespace composed_fixture {
// Compose an image, move it to system memory and read it back through a
// script snapshot. The pixels have to survive every order of use.
inline bool round_trip(ef::Kernels &kernels,ef::u32 width,ef::u32 height,ef::u32 mips) {
    using namespace ef;
    const auto root=std::filesystem::absolute("gpu-case");
    constexpr const char *value="float4 value(uint2 p){return float4(p.x&255,p.y&255,(p.x>>8)|((p.y>>8)<<4),255)/255;}\n";
    const auto compose=root/"compose.hlsl",edit=root/"compose-edit.hlsl",check=root/"compose-check.hlsl";
    std::ofstream(compose)<<value<<"RWTexture2D<float4> target : register(u0);\n"
        "[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){target[p.xy]=value(p.xy);}\n";
    std::ofstream(edit)<<"RWTexture2D<float4> target : register(u0);\n"
        "[numthreads(1,1,1)] void main(){target[uint2(9,5)]=0;}\n";
    std::ofstream(check)<<value<<"Texture2D<float4> source : register(t0);\nRWStructuredBuffer<uint> different : register(u1);\n"
        "[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){\n"
        "    if (any(abs(source.Load(int3(p.xy,0))-value(p.xy))>.001)) InterlockedAdd(different[0],1);\n}\n";
    View image{std::make_shared<Data>()};
    image.data->image=true;
    image.data->width=width;image.data->height=height;image.data->mips=mips;
    auto run=[&](const std::filesystem::path &file,const View &target,bool whole) {
        Compute cs{};
        cs.groups={whole?width/8:1,whole?height/8:1,1};
        cs.uav[0]=target;
        return kernels.execute(file,cs);
    };
    auto different=[&](const View &source) {
        Compute cs{};
        cs.groups={width/8,height/8,1};
        cs.inputs[0]=source;
        auto &out=cs.uav[1];
        out.data=std::make_shared<Data>();
        out.data->stride=4;
        out.data->bytes=std::make_shared<Bytes>(4);
        u32 n=UINT32_MAX;
        if (kernels.execute(check,cs)) std::memcpy(&n,out.read().data(),4);
        return n;
    };
    constexpr uint64_t budget=1ull<<30;
    uint64_t now=GetTickCount64();
    // Age the image, report a full card and let the move run.
    auto pressure=[&](const Texture &t) {
        // The worker that looks for repeated blocks holds a lease meanwhile.
        now+=3000;
        for (int i=0;i<1000 && t.shareable && !t.settled;++i) {Sleep(1);kernels.advance_images(now+=100);}
        now+=60'000;
        kernels.advance_images(now);
        kernels.image_budget(budget,budget,budget);
        kernels.advance_images(now);
    };
    auto settle=[&](const Texture &t) {
        for (int i=0;i<1000 && t.resident();++i) {Sleep(1);kernels.advance_images(now);}
        return !t.resident() && t.parked.buffer;
    };
    auto stay=[&](const Texture &t) {
        for (int i=0;i<100;++i) {Sleep(1);kernels.advance_images(now);}
        return t.resident() && !t.parked.buffer;
    };
    kernels.advance_images(now);
    kernels.take_stats();
    if (!run(compose,image,true) || !image.data->texture) return false;
    const auto &t=*image.data->texture;
    if (!t.composed || t.leased() || t.mips!=mips) return false;
    // A retained draw shares the texture and must not hold it on the card.
    const auto snapshot=image.record();
    auto held=kernels.image(snapshot);
    if (held.get()!=&t || !t.leased()) return false;
    pressure(t);
    if (!stay(t)) return false;
    held.reset();
    pressure(t);
    if (!settle(t)) return false;
    auto stats=kernels.take_stats();
    if (stats.parks!=1 || stats.restores || stats.parkedImages!=1 || stats.parkedBytes<uint64_t(width)*height*4) return false;
    if (different(snapshot) || !t.resident() || t.parked.buffer || snapshot.data->texture!=image.data->texture) return false;
    stats=kernels.take_stats();
    if (stats.restores!=1 || stats.parkedImages || !stats.composedImages) return false;
    std::cout<<"Composed image "<<width<<'x'<<height<<" restore ms="<<stats.restoreNs/1e6<<'\n';

    // A use while the copy is running keeps the image where it is.
    pressure(t);
    kernels.advance_images(++now);
    if (!kernels.image(image) || !stay(t) || different(image)) return false;
    // A write goes to the restored pixels and leaves the snapshot alone.
    pressure(t);
    if (!settle(t) || !run(edit,image,false) || different(image)!=1 || different(snapshot)) return false;
    // Dropping the script data frees an image that is still parked.
    const auto edited=image.data->texture;
    pressure(*edited);
    return settle(*edited);
}
inline bool verify(ef::Kernels &kernels) {
    return round_trip(kernels,4096,4096,1) && round_trip(kernels,2048,512,4);
}
}
