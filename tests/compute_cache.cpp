#include "compute/module_cache.h"
#include "shader/shader.h"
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
    ComputeModules cold;
    cold.open(dir);
    const auto a=cold.compile(first,error),b=cold.compile(second,error);
    CHECK(!a.empty() && !b.empty() && a!=b);
    ComputeModules warm;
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
    ComputeModules disabled;
    disabled.open(hlsl);
    CHECK(disabled.compile(first,error)==a && disabled.take_hits()==0);
    CHECK(compile_hlsl(first,VK_SHADER_STAGE_COMPUTE_BIT,error)==a);
}
