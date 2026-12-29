#include "script/scripts.h"
#include <algorithm>
#include <fstream>
#include <iostream>

using namespace ef;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"Failed "<<__LINE__<<": " #x "\n";return 1;}}while(0)

namespace {
constexpr auto header=R"(struct V2P {
    float4 pos : SV_Position;
    nointerpolation uint id : TEXCOORD0;
    nointerpolation uint4 raw_bits : TEXCOORD1;
};
)";
void write_vertex(const fs::path &path,unsigned slot,std::string name,std::string rows) {
    std::ofstream(path)<<header<<"cbuffer "<<name<<" : register(b"<<slot<<") {float4 "<<rows<<R"([4096];};
V2P main(uint id : SV_VertexID) {
    V2P o;
    // The source binding need not agree with the name.
    float x=-0.98+(id%64)*0.03;
    float y=-0.98+(id/64)*0.03;
    o.pos=float4(x,y,0.5,1.0);
    o.id=id;
    o.raw_bits=asuint()"<<rows<<R"([id]);
    return o;
}
)";
}
void write_pixel(const fs::path &path,bool change=false) {
    std::ofstream(path)<<header<<R"(RWStructuredBuffer<uint4> DumpedCB1_UAV : register(u7);
float4 main(V2P i) : SV_Target {
    DumpedCB1_UAV[i.id] = i.raw_bits;
    return float4(0,0,0,)"<<int(change)<<");\n}\n";
}
}
int main() {
    const auto mods=fs::path("crossib-extract-case/Mods");
    fs::create_directories(mods);
    write_vertex(mods/"capture.hlsl",1,"CaptureCB1","capture_cb1_data");
    write_vertex(mods/"sleeve.hlsl",2,"CB2","cb2_data");
    for (unsigned i=1;i<=3;++i)
        write_vertex(mods/("source"+std::to_string(i)+".hlsl"),i,"CB1","cb1_data");
    write_pixel(mods/"bits.hlsl");
    auto write=[&](unsigned count=4096,bool contract=false) {
        std::ofstream out(mods/"test.ini");
        out<<R"(namespace=sample
[ResourceDumpedCB1_UAV]
type=RWStructuredBuffer
stride=16
array=4096
[ResourceDumpedCB1_SRV]
type=Buffer
stride=16
array=4096
)";
        for (auto shader:{"capture","sleeve","source1","source2","source3"}) {
            out<<"[CustomShader"<<shader<<"]\nvs="<<shader<<R"(.hlsl
ps=bits.hlsl
ps-u7=ResourceDumpedCB1_UAV
depth_enable=false
blend=ADD SRC_ALPHA INV_SRC_ALPHA
cull=none
topology=point_list
draw=)"<<count<<R"(,0
ps-u7=null
ResourceDumpedCB1_SRV=copy ResourceDumpedCB1_UAV
)";
        }
        out<<R"([Constants]
global $calls=0
[TextureOverridePart]
hash=abcdef12
match_index_count=3
handling=skip
drawindexed=3,0,0
$calls=$calls+1
if vs==200
    run=CustomShaderCapture
elif vs==201
    run=CustomShaderSleeve
elif vs==204
    run=CustomShaderSource2
elif vs==205
    run=CustomShaderSource3
elif vs==206
    run=CustomShaderSource1
endif
if first_instance==1 || @ps-u7
    run=CommandListMissing
endif
vs-t0=ref ResourceDumpedCB1_SRV
vs-t1=ref ResourceDumpedCB1_UAV
drawindexed=3,3,0
[TextureOverrideRebound]
hash=abcdef13
match_index_count=3
handling=skip
vs-cb2=ref ResourceDumpedCB1_SRV
run=CustomShaderSleeve
vs-t0=ref ResourceDumpedCB1_SRV
drawindexed=3,0,0
)";
        if (contract) out<<R"(
[TextureOverrideProvider]
hash=abcdef14
match_index_count=3
$selected=vs
if vs==200 || vs==201 || vs==204 || vs==205
    if vs==205
        run=CustomShaderSource3
    elif vs==201 || vs==204
        run=CustomShaderSource2
    elif vs==200
        run=CustomShaderSource1
    endif
    vs-t0=ref ResourceDumpedCB1_SRV
    if vs==205
        vs-cb3=ref ResourceDumpedCB1_SRV
    elif vs==201 || vs==204
        vs-cb2=ref ResourceDumpedCB1_SRV
    else
        vs-cb1=ref ResourceDumpedCB1_SRV
    endif
endif
if vs==202 || vs==203
    vs-t0=ref ResourceDumpedCB1_SRV
    vs-cb2=ref ResourceDumpedCB1_SRV
endif
handling=skip
drawindexed=3,0,0
)";
    };
    write();
    Scripts vm;
    vm.load(mods);
    CHECK(!vm.stats().invalid && !vm.stats().graphicsPasses);
    Input in{0xabcdef12,3};
    in.vertex.bound=true;in.vertex.declared=true;in.vertex.filterSet=true;
    for (int i:{1,2,3}) {
        in.vertex.cbType[i]=2;
        in.vsDeclaredBytes[i]=16*(i==1?4096:4091);
        in.vsSize[i]=4091;
    }
    Bytes data(65536);
    unsigned length=0,slot=0;
    in.resolve=[&](std::string_view name) {
        if (!name.starts_with("vs-cb")) return View{};
        slot=name.back()-'0';
        View v{std::make_shared<Data>()};
        v.original=DrawSlots::source_slot(DrawSlots::VertexConstants,slot);
        v.data->stride=16;
        v.length=length;
        v.data->mapped=[&]{return std::span<const unsigned char>(data);};
        return v;
    };
    auto run=[&](unsigned filter) {
        slot=0;in.vertexFilter=float(filter);
        return vm.execute(in);
    };
    Bytes previous;
    for (unsigned filter:{200,201,202,203,204,205,206}) {
        const unsigned expected=filter==200 || filter==206?1:filter==201 || filter==204?2:filter==205?3:0;
        length=in.vsDeclaredBytes[expected];
        for (size_t i=0;i<data.size();++i) data[i]=static_cast<unsigned char>(i*13+filter);
        auto result=run(filter);
        if (result.failed) std::cerr<<result.reason<<'\n';
        CHECK(!result.failed && result.skip && result.draws.size()==2 && slot==expected);
        auto &bindings=result.draws.back().slots;
        auto &srv=bindings.get(DrawSlots::VertexViews,0);
        auto &uav=bindings.get(DrawSlots::VertexViews,1);
        CHECK(srv.data && uav.data && srv.data!=uav.data && !srv.data->structured && uav.data->structured);
        if (expected) {
            previous.assign(data.begin(),data.begin()+length);
            previous.resize(65536);
        }
        CHECK(std::ranges::equal(srv.read(),previous) && std::ranges::equal(uav.read(),previous));
    }
    // A failure after publication must still undo both buffers and the
    // earlier draw. A missing tail in the actual mapping is never padding.
    auto rejected=[&] {
        const auto before=vm.value("$\\sample\\calls");
        const auto bad=run(200);
        return bad.failed && !bad.skip && bad.draws.empty() && before==vm.value("$\\sample\\calls");
    };
    data[0]^=0xff;
    in.start=1;
    CHECK(rejected());
    in.start=0;
    length=16*4091;
    CHECK(rejected());
    length=65536;
    data.resize(65520);
    CHECK(rejected());
    data.resize(65536);
    in.vertex.cbType[1]=1;
    CHECK(rejected());
    in.vertex.cbType[1]=2;
    in.vsDeclaredBytes[1]=65520;
    CHECK(rejected());
    const auto restored=run(202);
    CHECK(restored.draws.size()==2);
    for (unsigned index:{0,1}) CHECK(std::ranges::equal(
        restored.draws.back().slots.get(DrawSlots::VertexViews,index).read(),previous));
    auto rebound=in;
    rebound.hash=0xabcdef13;
    const auto second=vm.execute(rebound);
    CHECK(!second.failed && second.draws.size()==1 && previous.back()!=0);
    CHECK(std::ranges::equal(second.draws.front().slots.get(DrawSlots::VertexViews,0).read(),previous));
    // A different pixel result, command count or register must stay on the
    // graphics path even if the author reused a known shader filename.
    write_pixel(mods/"bits.hlsl",true);
    vm.load(mods);
    CHECK(vm.stats().graphicsPasses==5);
    write_pixel(mods/"bits.hlsl");
    write(4095);
    vm.load(mods);
    CHECK(vm.stats().graphicsPasses==5);
    write();
    write_vertex(mods/"source1.hlsl",4,"CB1","cb1_data");
    vm.load(mods);
    CHECK(vm.stats().graphicsPasses==1);

    // A verified producer/consumer pair can classify its own reads. A
    // mismatched extractor must not turn the same guard into a match.
    write(4096,true);
    vm.load(mods);
    CHECK(!vm.stats().legacyVertexFilters);
    write_vertex(mods/"source1.hlsl",1,"CB1","cb1_data");
    vm.load(mods);
    CHECK(vm.stats().legacyVertexFilters==1);
    auto automatic=in;
    automatic.hash=0xabcdef14;
    automatic.vertex.filterSet=false;
    automatic.vertexFilter=-1;
    automatic.legacyVertex=CrossIBVertex::Pose;
    automatic.vsDeclaredBytes[1]=length=65536;
    slot=0;
    CHECK(!vm.execute(automatic).failed && slot==1 && vm.value("$\\sample\\selected")==200);
    automatic.legacyVertex=CrossIBVertex::Material;
    CHECK(!vm.execute(automatic).failed && vm.value("$\\sample\\selected")==202);
    automatic.vertex.filterSet=true;
    automatic.vertexFilter=1;
    CHECK(!vm.execute(automatic).failed && vm.value("$\\sample\\selected")==1);
    automatic.vertex.implicitFilter=true;
    CHECK(!vm.execute(automatic).failed && vm.value("$\\sample\\selected")==202);
    automatic.vertex.implicitFilter=false;
    automatic.vertexFilter=41;
    CHECK(!vm.execute(automatic).failed && vm.value("$\\sample\\selected")==41);
}
