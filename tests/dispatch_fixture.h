#pragma once
#include "compute/kernels.h"
#include "image_container.h"
#include <cmath>
#include <cstring>
#include <fstream>

namespace dispatch_fixture {
inline bool sparse_poses(ef::Kernels &kernels) {
    using namespace ef;
    const auto path=std::filesystem::absolute("gpu-case/sparse-poses.hlsl");
    std::ofstream(path)<<R"(
        StructuredBuffer<uint> a : register(t0);
        StructuredBuffer<uint> b : register(t1);
        RWStructuredBuffer<uint4> result : register(u0);
        [numthreads(1,1,1)] void main() {
            uint n,m,s;
            a.GetDimensions(n,s);
            b.GetDimensions(m,s);
            result[0]=uint4(a[0],b[0],n+a[1]+a[n-1],m+b[1]+b[m-1]);
        }
    )";
    auto update=[](const View &v,u32 first,u32 second) {
        const u32 values[]{first,second};
        std::memcpy(v.write().data(),values,sizeof(values));
        v.data->zeroFrom=second?8:4;
    };
    auto pose=[&](u32 first,size_t size=2u<<20) {
        View v{std::make_shared<Data>()};
        v.data->bytes=std::make_shared<Bytes>(size);
        v.data->stride=4;
        update(v,first,first+100);
        return v;
    };
    Compute cs{};
    cs.groups={1,1,1};
    auto &out=cs.uav[0];
    out.data=std::make_shared<Data>();
    out.data->stride=16;
    out.data->bytes=std::make_shared<Bytes>(16);
    auto run=[&](const View &a,const View &b) {
        cs.inputs[0]=a;cs.inputs[1]=b;
        std::memset(out.write().data(),0,16);
        u32 x[2],y[2];
        std::memcpy(x,a.read().data(),8);
        std::memcpy(y,b.read().data(),8);
        const u32 expected[]{x[0],y[0],u32(a.size()/4)+x[1],u32(b.size()/4)+y[1]};
        return kernels.execute(path,cs) && !std::memcmp(out.read().data(),expected,16);
    };
    const auto a=pose(1),b=pose(2),c=pose(3),d=pose(4);
    kernels.take_stats();
    if (!run(a,b) || !run(c,d)) return false;
    update(a,1,101);
    if (!run(a,b) || !run(c,d)) return false;
    const auto warm=kernels.take_stats();
    if (warm.sparseUploads!=4 || warm.sparseHits!=4 || warm.replays!=2 || warm.dispatches!=2) return false;
    // Shrinking a prefix must clear its tail and invalidate only its own replays.
    update(a,5,0);
    if (!run(a,b) || !run(c,d)) return false;
    const auto changed=kernels.take_stats();
    if (changed.sparseUploads!=1 || changed.sparseHits!=3 || changed.replays!=1 ||
        changed.dispatches!=1 || changed.inputBytes!=8+16) return false;
    // Only one of these two inputs can fit. Keep it pinned until submission,
    // then allow the two smaller windows to share the budget again.
    if (!run(pose(6,8u<<20),pose(7,8u<<20))) return false;
    if (kernels.take_stats().sparseUploads!=1 || !run(a,b)) return false;
    return kernels.take_stats().sparseUploads==2;
}

// Typed buffers in formats that have no plain scalar type, and files with
// several layers. The shader reads each through its own kind of view.
inline bool formats_and_layers(ef::Kernels &kernels) {
    using namespace ef;
    const auto folder=std::filesystem::absolute("gpu-case");
    const auto path=folder/"formats-layers.hlsl";
    std::ofstream(path)<<R"(
        Texture2DArray<float4> layers : register(t0);
        TextureCube<float4> cube : register(t1);
        Buffer<float4> bytes : register(t2);
        Buffer<float2> halves : register(t3);
        Texture2D<float4> alpha : register(t4);
        Texture2D<float4> first : register(t5);
        SamplerState linearClamp : register(s0);
        RWStructuredBuffer<float4> result : register(u0);
        [numthreads(1,1,1)] void main() {
            uint w,h,n;
            layers.GetDimensions(w,h,n);
            result[0]=float4(layers.Load(int4(1,1,2,0)).x,layers.Load(int4(0,0,1,1)).x,layers.Load(int4(0,0,0,0)).x,n);
            result[1]=float4(cube.SampleLevel(linearClamp,float3(0,-1,0),0).x,cube.SampleLevel(linearClamp,float3(1,0,0),0).x,
                             cube.SampleLevel(linearClamp,float3(0,0,-1),0).x,first.Load(int3(0,0,0)).x);
            result[2]=bytes[1];
            result[3]=float4(halves[1],alpha.Load(int3(0,0,0)).ra);
        }
    )";
    auto array=dds::extended(28,3);
    array.words[7]=2;
    std::string pixels;
    for (int layer=0;layer<3;++layer) for (int level=0;level<2;++level) pixels.append(level?4:16,char(layer*50+level*20+10));
    dds::write(folder/"layers.dds",array,pixels);
    pixels.clear();
    for (int face=0;face<6;++face) pixels.append(16,char(face*40+5));
    dds::write(folder/"cube.dds",dds::extended(28,1,4),pixels);
    dds::write(folder/"alpha.dds",dds::masked(2,8,{0,0,0,0xff}),std::string(4,char(51)));
    Compute cs{};
    cs.groups={1,1,1};
    const auto file=[&](u32 slot,const char *name) {
        cs.inputs[slot]=View{std::make_shared<Data>()};
        cs.inputs[slot].data->image=true;
        cs.inputs[slot].data->file=folder/name;
    };
    file(0,"layers.dds");file(1,"cube.dds");file(4,"alpha.dds");
    cs.inputs[5]=cs.inputs[0]; // a plain view of an array shows its first layer
    const auto buffer=[&](u32 slot,const char *format,std::initializer_list<unsigned char> bytes) {
        auto &data=cs.inputs[slot].data=std::make_shared<Data>();
        data->format=format;data->stride=4;
        data->bytes=std::make_shared<Bytes>(bytes);
    };
    buffer(2,"r8g8b8a8_snorm",{0,0,0,0,127,0x81,64,0});
    buffer(3,"r16g16_float",{0,0,0,0,0,0x3c,0,0xc1}); // 1 and -2.5
    auto &out=cs.uav[0].data=std::make_shared<Data>();
    out->stride=16;out->structured=true;
    out->bytes=std::make_shared<Bytes>(64);
    if (!kernels.execute(path,cs)) return false;
    const float expected[]{110,80,10,3*255.f, 125,5,205,10, 255,-255,64*255/127.f,0, 255,-2.5f*255,0,51};
    float actual[16];
    std::memcpy(actual,cs.uav[0].read().data(),64);
    for (int i=0;i<16;++i) if (std::abs(actual[i]*255-expected[i])>.6f) {
        std::cerr<<"formats and layers "<<i<<": "<<actual[i]*255<<" expected "<<expected[i]<<'\n';
        return false;
    }
    return cs.inputs[0].data->layers==3 && cs.inputs[1].data->layers==6;
}

inline bool vector_pairs(ef::Kernels &kernels) {
    using namespace ef;
    const auto path=std::filesystem::absolute("gpu-case/vector-pairs.hlsl");
    std::ofstream(path)<<R"(
        struct Vertex { float3 position; float3 normal; };
        StructuredBuffer<Vertex> inputVertices : register(t0);
        RWStructuredBuffer<Vertex> vertices : register(u5);
        [numthreads(1,1,1)] void main(uint i:SV_DispatchThreadID) {
            uint n,s,m,t;
            vertices.GetDimensions(n,s);
            inputVertices.GetDimensions(m,t);
            if (n==3 && m==3 && i<n)
                vertices[i].normal+=inputVertices[i].position+inputVertices[i].normal;
        }
    )";
    Compute cs{};
    cs.groups={3,1,1};
    auto make=[](u32 stride) {
        auto data=std::make_shared<Data>();
        data->stride=stride;
        data->bytes=std::make_shared<Bytes>(stride*3);
        return View{data};
    };
    for (u32 stride:{24u,32u}) {
        auto &in=cs.inputs[0],&out=cs.uav[5];
        in=make(stride);
        out=make(stride);
        for (u32 i=0;i<3;++i) {
            const float v[]{float(i+1),2,3,4,5,float(i+6)};
            for (auto &view:{in,out}) for (u32 j=0;j<2;++j)
                std::memcpy(view.write().data()+i*stride+j*stride/2,v+3*j,12);
        }
        const auto initial=*out.data->bytes;
        // The second call may be replayed from the padded scratch image.
        for (int pass=0;pass<2;++pass) {
            *out.data->bytes=initial;
            if (!kernels.execute(path,cs)) return false;
            for (u32 i=0;i<3;++i) {
                const float expected[]{float(i+1),2,3,float(i+9),12,float(2*i+15)};
                for (u32 j=0;j<2;++j)
                    if (std::memcmp(out.read().data()+i*stride+j*stride/2,expected+3*j,12)) return false;
            }
        }
    }
    return true;
}

inline bool signed_loads(ef::Kernels &kernels) {
    using namespace ef;
    const auto path=std::filesystem::absolute("gpu-case/signed.hlsl");
    std::ofstream(path)<<R"(
        Texture2D<int> tex : register(t0);
        Buffer<int> values : register(t1);
        Texture2D<int> empty : register(t2);
        RWStructuredBuffer<int4> result : register(u0);
        [numthreads(1,1,1)] void main() {
            result[0]=int4(tex.Load(int3(0,0,0)),tex.Load(int3(1,0,0)),values[0],empty.Load(int3(0,0,0)));
        }
    )";
    Compute cs{};
    cs.groups={1,1,1};
    auto &image=cs.inputs[0].data;
    image=std::make_shared<Data>();
    image->file=path.parent_path()/"signed.dds";image->image=true;
    u32 dds[39]{};
    dds[0]=0x20534444;dds[1]=124;dds[3]=1;dds[4]=2;dds[7]=1;dds[19]=32;
    dds[21]=0x30315844;dds[32]=43;dds[33]=3;dds[35]=1;
    dds[37]=u32(-654321);dds[38]=123;
    std::ofstream(image->file,std::ios::binary).write(reinterpret_cast<char *>(dds),sizeof(dds));
    auto &input=cs.inputs[1].data;
    input=std::make_shared<Data>();input->format="r32_uint";input->stride=4;
    input->bytes=std::make_shared<Bytes>(4);
    const int expected[]{-654321,123,-87,0};
    std::memcpy(input->bytes->data(),expected+2,4);
    auto &out=cs.uav[0];
    out.data=std::make_shared<Data>();out.data->stride=16;
    out.data->bytes=std::make_shared<Bytes>(16);
    if (!kernels.execute(path,cs) || out.read().size()!=16 || std::memcmp(out.read().data(),expected,16))
        return false;
    image=std::make_shared<Data>();
    image->file=path.parent_path()/"glow.dds";image->image=true;
    return !kernels.execute(path,cs);
}

inline bool verify(ef::Kernels &kernels) {
    using namespace ef;
    const auto path=std::filesystem::absolute("gpu-case/working_set.hlsl");
    std::ofstream(path)<<R"(
        Texture1D<float4> IniParams : register(t120);
        RWStructuredBuffer<float4> vertices : register(u2);
        [numthreads(1,1,1)] void main() { vertices[0].x+=IniParams[245].z; }
    )";
    Compute cs{};
    cs.groups={1,1,1};
    auto &out=cs.uav[2];
    out.data=std::make_shared<Data>();
    out.data->stride=16;
    out.data->bytes=std::make_shared<Bytes>(16);
    kernels.take_stats();
    for (unsigned pass=0;pass<3;++pass) {
        cs.params[245*4+2]=pass==2?2.f:1.f;
        for (unsigned i=0;i<13;++i) {
            cs.params[0]=float(pass*13+i);
            float v[]{float(i),3.f,4.f,5.f};
            std::memcpy(out.write().data(),v,sizeof(v));
            if (!kernels.execute(path,cs)) return false;
            v[0]+=cs.params[245*4+2];
            if (std::memcmp(out.read().data(),v,sizeof(v))) return false;
        }
        const auto stats=kernels.take_stats();
        if (stats.comparisons!=13 || stats.replays!=(pass==1?13:0) ||
            stats.dispatches!=(pass==1?0:13)) return false;
    }
    return true;
}
}
