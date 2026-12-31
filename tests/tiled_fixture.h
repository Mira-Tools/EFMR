#pragma once
#include "compute/kernels.h"
#include "compute/tiled_images.h"
#include "vulkan/resources/images.h"
#include <cstring>
#include <fstream>
#include <iostream>
#include <windows.h>

namespace tiled_fixture {
// Compose an image with empty, repeated and unique blocks, let the worker
// share its memory and read every texel back through each kind of use.
#define TILED_CHECK(x) do {if (!(x)) {std::cerr<<"Tiled image failed at "<<__LINE__<<": "<<#x<<'\n';return false;}} while (0)
inline bool round_trip(ef::Kernels &kernels,ef::u32 width,ef::u32 height,ef::u32 mips) {
    using namespace ef;
    const auto root=std::filesystem::absolute("gpu-case");
    constexpr const char *value="float4 value(uint2 p){\n"
        "    uint2 b=p/128;\n"
        "    if ((b.x+b.y)%4<2) return 0;\n"
        "    if ((b.x+b.y)%4==2) return float4(1,.4,.2,.6);\n"
        "    return float4(p.x&255,p.y&255,(p.x>>8)|((p.y>>8)<<4),255)/255;\n}\n";
    const auto compose=root/"tiled.hlsl",edit=root/"tiled-edit.hlsl",check=root/"tiled-check.hlsl";
    std::ofstream(compose)<<value<<"RWTexture2D<float4> target : register(u0);\n"
        "[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID){target[p.xy]=value(p.xy);}\n";
    std::ofstream(edit)<<"RWTexture2D<float4> target : register(u0);\n"
        "[numthreads(1,1,1)] void main(){target[uint2(9,5)]=1;}\n";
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
    // Later than any time the other fixtures have simulated.
    static uint64_t now=GetTickCount64()+3'600'000;
    auto settle=[&](const Texture &t) {
        now+=TiledImages::settleMs;
        for (int i=0;i<3000 && !t.tiled;++i) {Sleep(1);kernels.advance_images(now+=16);}
        return t.tiled!=0;
    };
    kernels.advance_images(now);
    TILED_CHECK(run(compose,image,true) && image.data->texture);
    auto &t=*image.data->texture;
    const auto snapshot=image.record();
    const auto before=kernels.take_stats().tiledImages;
    // A recorded draw keeps the storage it was given.
    auto held=kernels.image(snapshot);
    const auto view=held->sampled(0);
    TILED_CHECK(view && !t.tiled && t.allocation==t.full);
    TILED_CHECK(settle(t));
    TILED_CHECK(t.sampled(0)!=view && t.allocation<=t.full/2 && t.width==width && t.height==height && t.mips==mips);
    TILED_CHECK(kernels.image(snapshot)->sampled(0)==t.view && !different(snapshot) && !different(image));
    held.reset();
    auto stats=kernels.take_stats();
    TILED_CHECK(stats.tiledImages==before+1 && stats.tiledSaved>=t.full-t.allocation);
    std::cout<<"Tiled image "<<width<<'x'<<height<<" levels="<<mips<<" MiB="<<(t.full>>20)<<"->"<<(t.allocation>>20)
             <<" worker ms="<<stats.tileNs/1e6<<'\n';
    // Script writes need ordinary storage and leave the snapshot alone.
    TILED_CHECK(run(edit,image,false) && !image.data->texture->tiled && image.data->texture!=snapshot.data->texture);
    TILED_CHECK(different(image)==1 && !different(snapshot) && snapshot.data->texture->tiled);
    // System memory holds all texels of an image that only had some in memory.
    constexpr uint64_t budget=1ull<<30;
    now+=60'000;
    kernels.advance_images(now);
    kernels.image_budget(budget,budget,budget);
    for (int i=0;i<1000 && t.resident();++i) {Sleep(1);kernels.advance_images(now);}
    TILED_CHECK(!t.resident());
    TILED_CHECK(!different(snapshot) && t.resident() && !t.tiled);
    TILED_CHECK(settle(t) && !different(snapshot));
    return true;
}
inline bool verify(ef::Kernels &kernels) {
    return round_trip(kernels,4096,4096,1) && round_trip(kernels,2048,4096,13);
}
#undef TILED_CHECK
}
