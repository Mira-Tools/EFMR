#pragma once
#include "compute/kernels.h"
#include <cstring>
#include <fstream>

namespace iteration_fixture {
inline bool large_single(ef::Kernels &kernels) {
    using namespace ef;
    const auto file=std::filesystem::absolute("gpu-case/large-output.hlsl");
    std::ofstream(file)<<R"(
StructuredBuffer<uint> delta : register(t2);
RWStructuredBuffer<uint4> mesh : register(u4);
[numthreads(64,1,1)] void main(uint i:SV_DispatchThreadID) {
    if ((i&3)!=1) mesh[i].y+=delta[i&63];
}
)";
    Compute cs;
    auto &source=cs.inputs[2];
    source.data=std::make_shared<Data>();
    source.data->stride=4;
    source.data->bytes=std::make_shared<Bytes>(256);
    for (u32 i=0;i<64;++i) std::memcpy(source.data->bytes->data()+4*i,&i,4);
    auto &out=cs.uav[4];
    out.data=std::make_shared<Data>();
    out.data->stride=16;
    out.data->bytes=std::make_shared<Bytes>(1u<<20,0x3c);
    Bytes expected=*out.data->bytes;
    auto run=[&](u32 groups,bool room) {
        constexpr uint64_t budget=1ull<<30;
        kernels.image_budget(room?0:budget,budget,budget);
        cs.groups={groups,1,1};
        const bool local=groups>=1024 && room;
        if (!kernels.execute(file,cs)) return false;
        const auto stats=kernels.take_stats();
        if (stats.localSingles!=unsigned(local) || stats.dispatches!=1 || stats.localBatches ||
            stats.readbackBytes!=expected.size() || (!room && stats.localCapacity)) return false;
        for (u32 i=0;i<groups*64;++i) if ((i&3)!=1) {
            auto *field=expected.data()+16*i+4;
            u32 word;
            std::memcpy(&word,field,4);
            word+=i&63;
            std::memcpy(field,&word,4);
        }
        return expected==*out.data->bytes;
    };
    const auto start=GetTickCount64();
    kernels.advance_images(start);
    if (!run(1024,true) || !run(1023,true) || !run(1024,false) || !run(1024,true)) return false;
    kernels.advance_images(start+4999);
    kernels.image_budget(0,1ull<<30,1ull<<30);
    if (!kernels.take_stats().localCapacity) return false;
    kernels.advance_images(start+5000);
    kernels.image_budget(0,1ull<<30,1ull<<30);
    return !kernels.take_stats().localCapacity;
}

inline bool verify(ef::Kernels &kernels) {
    using namespace ef;
    const auto shader=std::filesystem::absolute("gpu-case/iterate.hlsl");
    std::ofstream(shader)<<R"(
StructuredBuffer<uint> values : register(t2);
StructuredBuffer<uint> addend : register(t3);
RWStructuredBuffer<uint> result : register(u1);
[numthreads(64,1,1)] void main(uint i:SV_DispatchThreadID) {
    result[i]=result[i]+values[(i+1)%16384]*3+addend[i];
}
)";
    auto buffer=[](u32 x) {
        View v{std::make_shared<Data>()};
        v.data->bytes=std::make_shared<Bytes>(65536);
        v.data->stride=4;
        auto p=v.write();
        for (u32 i=0;i<16384;++i) {x+=i+1;std::memcpy(p.data()+4*i,&x,4);}
        return v;
    };
    auto input=[&] {
        Compute cs{};
        cs.groups={256,1,1};
        cs.inputs[2]=buffer(3);
        cs.inputs[3]=buffer(100);
        cs.uav[1]=buffer(5);
        return cs;
    };
    auto serial=input();
    kernels.finish_prewarm();
    for (u32 i=0;i<8;++i) {
        if (!kernels.execute(shader,serial)) return false;
        std::swap(serial.inputs[2],serial.uav[1]);
    }
    kernels.take_stats();
    for (bool room:{true,false,true}) {
        kernels.image_budget(room?0:1ull<<30,1ull<<30,1ull<<30);
        auto cs=input();
        cs.iterations={8,2,1};
        if (!kernels.execute(shader,cs) || !cs.iterations.completed) return false;
        const auto stats=kernels.take_stats();
        if (stats.batches!=1 || stats.mergedDispatches!=7 || stats.dispatches!=1 ||
            stats.localBatches!=unsigned(room) || stats.readbackBytes!=131072 ||
            *cs.inputs[2].data->bytes!=*serial.inputs[2].data->bytes ||
            *cs.uav[1].data->bytes!=*serial.uav[1].data->bytes) return false;
    }
    auto conflict=input();
    conflict.inputs[3]=conflict.inputs[2];
    conflict.iterations={8,2,1};
    return kernels.execute(shader,conflict) && !conflict.iterations.completed && !kernels.take_stats().batches &&
           large_single(kernels);
}
}
