#include "efmi/texture_difference.h"
#include "script/scripts.h"
#include <array>
#include <fstream>
#include <iostream>

using namespace ef;
#define CHECK(x) do { if (!(x)) {std::cerr<<"Failed "<<__LINE__<<": " #x "\n";return 1;} } while (0)

namespace {
Bytes pattern(unsigned step,unsigned row,unsigned seed) {
    Bytes pixels(9*8*4);
    for (unsigned i=0;i<pixels.size();++i)
        pixels[i]=static_cast<unsigned char>(20+((i/4%9)*step+(i/36)*row+seed)%200);
    return pixels;
}

void dds(const std::filesystem::path &file,const Bytes &pixels) {
    std::array<u32,32> h{0x20534444,124,0,8,9,36,0,1};
    h[19]=32;h[22]=32;h[23]=255;
    std::ofstream out(file,std::ios::binary);
    out.write(reinterpret_cast<const char *>(h.data()),sizeof(h));
    out.write(reinterpret_cast<const char *>(pixels.data()),pixels.size());
}
}
int main() {
    const auto mods=std::filesystem::path("texture-filter-case/Mods");
    std::filesystem::create_directories(mods);
    CHECK(difference_level(4096,1024,13)==2 && difference_level(2048,2048,2)==1);
    CHECK(!difference_level(512,200,10) && !difference_level(1,1,1));
    CHECK(difference_distance(0,1)==64 && !difference_distance(0,0) && difference_distance(3,5)==2);
    // Independent 9x8 vectors from the XXMI sampler checks.
    constexpr uint64_t hashA=0x1042084108210420ull,hashB=0x8891112222444888ull;
    const auto a=pattern(37,91,11),b=pattern(53,29,7);
    CHECK(texture_difference(a,28,9,8)==hashA && texture_difference(b,28,9,8)==hashB);
    CHECK(!texture_difference(a,28,10,8) && !texture_difference(a,42,9,8));
    std::array<unsigned char,4> gray{128,128,128,255};
    CHECK(texture_difference(gray,28,1,1)==0x00ff00ff00ffffffull);
    CHECK(texture_difference(gray,29,1,1)==0x000700070007ffffull);
    std::array<unsigned char,16> block{255,255};
    CHECK(texture_difference(std::span(block).first(8),71,4,4)==UINT64_MAX);
    CHECK(texture_difference(block,83,3,2)==0xffff00000000ffffull);
    block.fill(255);block[0]=0xc0; // BC7 mode 6, all endpoints white.
    CHECK(texture_difference(block,99,4,4)==UINT64_MAX);
    block[0]=0;
    CHECK(!texture_difference(block,99,4,4));
    const std::array<unsigned char,8> cyan{0,0,0,60,0,60,0,60};
    CHECK(texture_difference(cyan,10,1,1)==0x0000ffffffffffffull);
    dds(mods/"a.dds",a);
    CHECK(file_difference(mods/"a.dds",0)==hashA && !file_difference(mods/"a.dds",87));
    dds(mods/"b.dds",b);
    CHECK(file_difference(mods/"b.dds",28)==hashB);
}
