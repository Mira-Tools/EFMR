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
    std::ofstream(mods/"test.ini")<<R"(namespace=filters
[FilterEmpty]
[FilterProxy]
[FilterA]
match_format=DXGI_FORMAT_R8G8B8A8_UNORM
match_dhash=1042084108210420
match_confidence=1
[FilterNear]
match_format=R8G8B8A8_UNORM
match_dhash=0x1042084108210421
match_confidence=.984375
[FilterB]
match_dhash=8891112222444888
[ResourceA]
filename=a.dds
[ResourceB]
filename=b.dds
[TextureOverrideMatch]
hash=12345678
match_index_count=3
$empty=@FilterEmpty
FilterProxy=ref FilterA
$alias=@FilterProxy === @FilterA
$format=FilterProxy->Format
$confidence=FilterProxy->Confidence
$file=ResourceA->HammingDistance(FilterProxy)
$bound=ps-t2->HammingDistance(FilterB)
$unavailable=ps-t5->HammingDistance(FilterB)
$missing=ps-t7->HammingDistance(FilterB)
FilterProxy=null
$reset=@FilterProxy
FilterProxy=copy FilterA
$copy=@FilterProxy !== @FilterA && FilterProxy->Format == 28
run=SnapshotInitialTextures
ps-t[FilterNear]=ref ResourceB
drawindexed=3,0,0
ps-t[FilterProxy]=ref ResourceA
ps-t[FilterNear]=ref ResourceB
drawindexed=3,3,0
run=RestoreInitialTextures
drawindexed=3,6,0
handling=skip
[TextureOverrideFail]
hash=12345679
match_index_count=3
FilterProxy=copy FilterB
run=CommandListMissing
[TextureOverrideRecover]
hash=1234567a
match_index_count=3
handling=skip
ps-t[FilterProxy]=ResourceA
drawindexed=3,0,0
)";
    Scripts vm;
    vm.load(mods);
    CHECK(vm.stats().textureFiltering && !vm.stats().invalid);
    Input input{0x12345678,3};
    input.pixelViews=6;
    input.resolve=[&](std::string_view name) {
        if (name.size()!=5 || !name.starts_with("ps-t") || name[4]<'1' || name[4]>'5') return View{};
        const unsigned i=name[4]-'0';
        View v{std::make_shared<Data>()};
        v.original=DrawSlots::source_slot(DrawSlots::PixelViews,i);
        v.data->image=true;v.data->width=9;v.data->height=8;
        v.data->format=i==4?"dxgi87":"dxgi28";
        v.data->imageDifference=i==2?hashB:hashA;
        v.data->differenceFormat=i==5?0:i==4?87:28;
        return v;
    };
    auto result=vm.execute(input);
    if (result.failed) std::cerr<<result.reason<<'\n';
    CHECK(result.skip && !result.failed && result.draws.size()==3);
    CHECK(!vm.value("$\\filters\\empty") && !vm.value("$\\filters\\reset"));
    CHECK(vm.value("$\\filters\\alias")==1 && vm.value("$\\filters\\copy")==1);
    CHECK(vm.value("$\\filters\\format")==28 && vm.value("$\\filters\\confidence")==1);
    CHECK(!vm.value("$\\filters\\file") && !vm.value("$\\filters\\bound"));
    CHECK(vm.value("$\\filters\\missing")==-2 && vm.value("$\\filters\\unavailable")==-1);
    auto file=[](const Packet &packet,unsigned slot) {
        const auto &view=packet.slots.get(DrawSlots::PixelViews,slot);
        return view.data?view.data->file.filename():std::filesystem::path{};
    };
    for (unsigned slot:{1,3}) {
        CHECK(file(result.draws[0],slot)=="b.dds" && file(result.draws[1],slot)=="a.dds");
        CHECK(file(result.draws[2],slot).empty());
    }
    for (unsigned slot:{0,2,4,5}) CHECK(file(result.draws[0],slot).empty() && file(result.draws[1],slot).empty());
    input.hash=0x12345679;
    CHECK(vm.execute(input).failed);
    input.hash=0x1234567a;
    auto recovered=vm.execute(input);
    CHECK(!recovered.failed && recovered.draws.size()==1 && file(recovered.draws[0],3)=="a.dds");
    std::ofstream(mods/"test.ini")<<"[FilterEmpty]\n[FilterBroken]\nmatch_dhash=xyz\n";
    vm.load(mods);
    CHECK(vm.stats().invalid==1 && !vm.stats().textureFiltering);
}
