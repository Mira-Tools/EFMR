#include "compute/module_cache.h"
#include "shader/shader.h"
#include "shader/graphics.h"
#include <chrono>
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(c) do {if (!(c)) {std::cerr<<"line "<<__LINE__<<": " #c "\n";return 1;}} while(0)

int main() {
    auto dir=fs::absolute("compute-cache-case");
    auto cache=dir/"ShaderCache"/"EFMR"/"Compute";
    fs::create_directories(dir);
    auto hlsl=dir/"include-test.hlsl",header=dir/"value.hlsli";
    std::ofstream(hlsl)<<R"(#include "value.hlsli"
RWStructuredBuffer<uint> outputData : register(u0);
[numthreads(1,1,1)]
void main(){ outputData[0]=VALUE; }
)";
    auto source=[&](unsigned n) {
        std::ofstream(header)<<"#define VALUE "<<n<<"\n";
        std::string text;
        if (!include_file(hlsl,text)) return std::string{};
        return text;
    };
    const auto first=source(4),second=source(9);
    std::string error;
    ShaderModules cold;
    cold.open(dir);
    const auto a=cold.compile(first,error),b=cold.compile(second,error);
    CHECK(!a.empty() && !b.empty() && a!=b);
    ShaderModules warm;
    warm.open(dir);
    CHECK(warm.compile(first,error)==a && warm.compile(second,error)==b && warm.take_hits()==2);
    // The existing entries exactly fill the budget. A same-size repair
    // still works, but a third source must not displace either of them.
    uint64_t full=0;
    for (const auto &f:fs::directory_iterator(cache))
        if (f.path().extension()==".efspv") full+=f.file_size();
    warm.open(dir,full);
    const auto third=source(13);
    CHECK(!warm.compile(third,error).empty() && !warm.compile(third,error).empty() && warm.take_hits()==0);
    // On-disk bytes must never substitute another program or a partial write.
    for (const auto &f:fs::directory_iterator(cache)) {
        if (f.path().extension()!=".efspv") continue;
        auto size=f.file_size();
        std::fstream io(f.path(),std::ios::in|std::ios::out|std::ios::binary);
        io.seekp(std::streamoff(size-4));
        io.write("bad!",4);
    }
    CHECK(warm.compile(first,error)==a && warm.take_hits()==0);
    CHECK(warm.compile(first,error)==a && warm.take_hits()==1);
    for (const auto &f:fs::directory_iterator(cache))
        if (f.path().extension()==".efspv") std::ofstream(f.path(),std::ios::binary)<<"short";
    warm.open(dir);
    CHECK(warm.compile(second,error)==b && warm.take_hits()==0);
    CHECK(warm.compile("not a shader",error).empty());
    // A regular file cannot contain an application cache.
    ShaderModules disabled;
    disabled.open(hlsl);
    CHECK(disabled.compile(first,error)==a && disabled.take_hits()==0);
    CHECK(compile_hlsl(first,VK_SHADER_STAGE_COMPUTE_BIT,error)==a);

    const auto root=dir/std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto shader=root/"material.hlsl",params=root/"params.hlsli";
    const auto folder=root/"ShaderCache"/"EFMR"/"Graphics";
    fs::create_directories(root);
    std::ofstream(params)<<"#define SCALE 2.0\n";
    std::ofstream(shader)<<R"(#include "params.hlsli"
#ifdef VERTEX_SHADER
float4 main(float4 position : POSITION) : SV_Position {
    return float4(position.x*SCALE,position.yzw);
}
#else
float4 main() : SV_Target { return float4(1,0,SCALE,1); }
#endif
)";
    ShaderModules graphics;
    graphics.open(root,1u<<20,ShaderModules::Group::Graphics);
    GraphicsSources sources;
    auto vs=[&](bool invert)->const GraphicsSource & {
        return graphics_source(sources,shader,VK_SHADER_STAGE_VERTEX_BIT,invert,&graphics);
    };
    auto ps=[&]()->const GraphicsSource & {
        return graphics_source(sources,shader,VK_SHADER_STAGE_FRAGMENT_BIT,false,&graphics);
    };
    const auto normal=vs(false).words,flipped=vs(true).words,pixel=ps().words;
    CHECK(!normal.empty() && !flipped.empty() && normal!=flipped && !pixel.empty());
    CHECK(graphics.pending() && !fs::exists(folder) && graphics.take_compiled()==3);
    sources.clear();
    CHECK(vs(false).words==normal && graphics.take_hits()==1); // pending, no file yet
    graphics.flush();
    sources.clear();
    CHECK(!graphics.pending() && vs(false).words==normal && vs(true).words==flipped && ps().words==pixel);
    CHECK(graphics.take_hits()==3 && graphics.take_compiled()==0);
    // Disk entries hold the unlinked program. A changed game signature must
    // pass the usual link checks even when the HLSL has not changed.
    auto base=vs(false).reflection;
    std::vector<u32> linked;
    u32 extras{};
    CHECK(link_graphics(vs(false),base,2,linked,extras));
    base.inputFormat[0]=VK_FORMAT_UNDEFINED;
    CHECK(!link_graphics(vs(false),base,2,linked,extras));
    std::ofstream(params)<<"#define SCALE 3.0\n";
    sources.clear(); // F10
    CHECK(vs(false).words!=normal && graphics.take_hits()==0);
    std::ofstream(params)<<"#define SCALE 2.0\n";
    for (const auto &item:fs::directory_iterator(folder)) {
        std::fstream io(item.path(),std::ios::binary|std::ios::in|std::ios::out);
        io.seekg(4); // Change the build stamp but leave the valid payload intact.
        const auto old=io.get();
        io.seekp(4);io.put(char(old^1));
    }
    sources.clear();
    CHECK(vs(false).words==normal && graphics.take_hits()==0 && graphics.take_compiled()==2);
    graphics.flush();
    sources.clear();
    CHECK(vs(false).words==normal && graphics.take_hits()==1);
}
