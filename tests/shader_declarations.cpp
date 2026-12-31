#include "shader/predicates.h"
#include "shader/graphics.h"
#include "shader/regex.h"
#include "script/scripts.h"
#include <d3dcompiler.h>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace ef;
#define CHECK(x) do {if (!(x)) {std::cerr<<"Failure line "<<__LINE__<<": "<<#x "\n";return 1;}}while(0)
namespace {
constexpr char program[]=R"(Texture2D<int4> Signed : register(t0);
Texture2D<uint4> Unsigned : register(t1);
Texture3D<float4> Volume : register(t2);
Texture2DArray<float4> Layers : register(t3);
TextureCube<float4> Cube : register(t4);
Texture1D<float4> Ramp : register(t5);
Buffer<float4> Values : register(t6);
SamplerState s : register(s0);
struct V {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    nointerpolation uint4 id : TEXCOORD1;
    noperspective float3 axis : TEXCOORD2;
    centroid float4 tint : TEXCOORD3;
    sample float2 jitter : TEXCOORD4;
};
float4 main(V i) : SV_Target {
    int3 a=int3(i.position.xy,0);
    float4 c=float4(Signed.Load(a))+float4(Unsigned.Load(a));
    c+=Volume.SampleLevel(s,i.axis,0);
    c+=Layers.SampleLevel(s,float3(i.uv,i.id.x),0);
    c+=Cube.SampleLevel(s,i.axis,0);
    c+=Ramp.SampleLevel(s,i.jitter.x,0);
    return c*i.tint+Values[i.id.y];
})";

std::string disassemble(std::string_view source,const char *stage) {
    ID3DBlob *code{},*assembly{};
    if (FAILED(D3DCompile(source.data(),source.size(),nullptr,nullptr,nullptr,"main",stage,0,0,&code,nullptr)))
        return {};
    auto result=D3DDisassemble(code->GetBufferPointer(),code->GetBufferSize(),0,nullptr,&assembly);
    code->Release();
    if (FAILED(result)) return {};
    std::string resultText(static_cast<const char *>(assembly->GetBufferPointer()));
    assembly->Release();
    return resultText;
}

std::string reference() {
    std::istringstream in(disassemble(program,"ps_5_0"));
    std::string out;
    for (std::string line;std::getline(in,line);)
        if (line.starts_with("dcl_resource_") || line.starts_with("dcl_input_ps") || line.starts_with("dcl_output "))
            out+=line+"\n";
    return out;
}

constexpr char vertex[]=R"(
    cbuffer Frame : register(b0) {float4 camera;};
    cbuffer Actor : register(b1) {float4 actor;};
    cbuffer Poses : register(b2) {float4 poses[4091];};
    cbuffer Surface : register(b3) {float4 tint[11];};
    StructuredBuffer<float4> rows : register(t0);
    struct Varyings {
        float4 pos:SV_Position;
        float4 a:TEXCOORD0; float4 b:TEXCOORD1; float4 c:TEXCOORD2; float4 d:TEXCOORD3;
        float4 normal:TEXCOORD4; float mask:TEXCOORD5;
    };
    Varyings main(float4 a:POSITION, float4 b:NORMAL, float4 c:TEXCOORD0, float4 d:TEXCOORD1,
                  uint i:SV_InstanceID) {
        Varyings o;
        o.pos = camera + actor + poses[i] + tint[10] + rows[i];
        o.a=a; o.b=b; o.c=c; o.d=d;
        o.normal=normalize(b+d); o.mask=dot(o.normal,o.pos);
        return o;
    })";
}

int main() {
    auto compile=[](std::string_view text) {
        std::string error;
        auto words=compile_hlsl(text,VK_SHADER_STAGE_FRAGMENT_BIT,error);
        if (words.empty()) throw std::runtime_error(error);
        return words;
    };
    auto words=compile(program);
    auto ps=reflect(words);
    const auto actual=shader_declarations(ps,true,words),expected=reference();
    std::cout<<actual;
    if (expected.empty() || actual!="ps_5_0\n"+expected) {
        std::cerr<<"Expected:\n"<<expected;return 1;
    }
    constexpr u32 dims[]{D3D_SRV_DIMENSION_TEXTURE2D,D3D_SRV_DIMENSION_TEXTURE2D,D3D_SRV_DIMENSION_TEXTURE3D,
        D3D_SRV_DIMENSION_TEXTURE2DARRAY,D3D_SRV_DIMENSION_TEXTURECUBE,D3D_SRV_DIMENSION_TEXTURE1D,D3D_SRV_DIMENSION_BUFFER};
    CHECK(ps.t.size()==std::size(dims) && ps.t[0].sintImage && ps.t[1].uintImage);
    CHECK(!ps.t[0].float2D() && !ps.t[1].float2D());
    for (u32 i=0;i<ps.t.size();++i) CHECK(ps.t[i].dimension()==dims[i]);

    // Scalar loads through input pointers must keep the original vector lane.
    auto last=compile("float4 main(float4 v:TEXCOORD0):SV_Target {return v.w;}");
    CHECK(pixel_inputs(reflect(last),last)=="dcl_input_ps linear v1.w\n");
    auto dynamic=compile("uint lane; float4 main(float4 v:TEXCOORD0):SV_Target {return v[lane & 3];}");
    CHECK(!pixel_inputs(reflect(dynamic),dynamic));

    GraphicsSource replacement{words,ps};
    std::vector<u32> linked;u32 extras{};
    CHECK(link_graphics(replacement,ps,0,linked,extras));
    auto mismatch=ps;
    mismatch.t[0].sintImage=false;
    CHECK(!link_graphics(replacement,mismatch,0,linked,extras));
    mismatch=ps;mismatch.t[2].imageKind=Register::Cube;
    CHECK(!link_graphics(replacement,mismatch,0,linked,extras));

    const auto mods=std::filesystem::path("declarations-case/Mods");
    std::filesystem::create_directories(mods);
    std::ofstream(mods/"test.ini")<<R"ini(namespace=Declarations
[ShaderRegexWrongType]
shader_model=ps_5_0
filter_index=12
[ShaderRegexWrongType.Pattern]
dcl_resource_texture2d \(float,float,float,float\) t0\n
[ShaderRegexWrongInterpolation]
shader_model=ps_5_0
filter_index=14
[ShaderRegexWrongInterpolation.Pattern]
dcl_input_ps linear v4\.xyzw\n
[ShaderRegexMatch]
shader_model=ps_5_0
filter_index=17
[ShaderRegexMatch.Pattern]
dcl_resource_texture2d \(sint,sint,sint,sint\) t0\n
[ShaderRegexMatch.Pattern2]
dcl_input_ps constant v2\.xy\ndcl_input_ps linear noperspective v3\.xyz\ndcl_input_ps linear centroid v4\.xyzw\ndcl_input_ps linear sample v5\.x\n
[Constants]
global $ranges=0
global $empty=0
global $metadata=0
[TextureOverrideProbe]
hash=1234abcd
match_index_count=3
ps-t1=null
$ranges=ps->srv_slot_count*10000+ps->srv_first_slot*100+ps->srv_last_slot
$empty=(vs->srv_first_slot == -1) && (vs->srv_last_slot == -1) && (vs->srv_slot_count == 0) && (vs->srv_dimension(0) == -1) && (vs->cb_size(0) == -1)
$metadata=(ps->cb_slot_count == 2) && (ps->cb_first_slot == 2) && (ps->cb_last_slot == 5) && (ps->srv_type(0) == 0) && (ps->srv_stride(0) == -1) && (ps->srv_dimension(3) == 8) && (ps->cb_size(2) == 32)
)ini";
    Scripts vm;vm.load(mods);
    const auto &rules=vm.shader_predicates();
    CHECK(rules.size()==3 && !vm.stats().unsupportedRegex && !vm.stats().invalid);
    CHECK(match_declarations({},ps,rules,{},{},words).pixel==17);
    CHECK(!match_declarations({},ps,rules).pixel);
    auto changed=std::string(program);
    changed.replace(changed.find("centroid float4"),8,"linear");
    auto other=compile(changed);
    CHECK(match_declarations({},reflect(other),rules,{},{},other).pixel==14);

    // Declaration ranges do not change when a script unbinds t1. Only
    // declared slots count, including holes and an unbound volume.
    Input in{0x1234abcd,3};
    in.vertex.declared=in.pixel.declared=true;
    in.pixel.cbType[2]=1;in.pixel.cbType[5]=2;in.psSize[2]=32;
    in.pixel.type[1]=in.pixel.type[3]=in.pixel.type[9]=1;
    in.pixel.dimension[3]=ps.t[2].dimension();
    auto result=vm.execute(in);
    CHECK(result.matched && !result.failed && !vm.stats().errors);
    CHECK(vm.value("$\\declarations\\ranges")==30109);
    CHECK(vm.value("$\\declarations\\empty")==1);
    CHECK(vm.value("$\\declarations\\metadata")==1);
    // Verify the same two independent tests on the original DXBC text
    // and on the SPIR-V produced from this HLSL program.
    std::string error;
    auto vsCode=compile_hlsl(vertex,VK_SHADER_STAGE_VERTEX_BIT,error);
    CHECK(!vsCode.empty());
    auto vs=reflect(vsCode);
    auto dx=disassemble(vertex,"vs_5_0");
    const std::string outputs=R"rx((?s)dcl_constantbuffer CB2\[4\d{3}\], dynamicIndexed\n.*?dcl_constantbuffer CB3\[11\], immediateIndexed\n.*?dcl_output o(?:6|7)\.x\ndcl_temps \d+\n)rx";
    const std::string inputs=R"rx(dcl_resource_structured t0, 16\n(?:dcl_[^\n]*\n)*?dcl_input v2\.xyzw\ndcl_input v3\.xyzw\n)rx";
    CHECK(apply_pattern(dx,outputs,{}) && apply_pattern(dx,inputs,{}));
    std::ofstream(mods/"test.ini")<<"[ShaderRegexVertex]\nshader_model=vs_5_0\nfilter_index=43\n"
        "[ShaderRegexVertex.Pattern]\n"<<outputs<<"\n[ShaderRegexVertex.Pattern2]\n"<<inputs<<"\n";
    vm.load(mods);
    CHECK(vm.stats().shaderPredicates==1 && !vm.stats().unsupportedRegex);
    CHECK(match_declarations(vs,{},vm.shader_predicates()).vertex==43);
    vs.outputFormat[7]=VK_FORMAT_R32_SFLOAT;
    CHECK(!match_declarations(vs,{},vm.shader_predicates()).vertex);
    // DXBC stores the second UV as o1.zw even when it follows several
    // other semantics. SPIR-V still has separate locations 0 and 4.
    std::string packed(vertex);
    packed.resize(packed.find("struct Varyings"));
    packed+=R"(
        struct Varyings {
            float4 pos:SV_Position;
            float2 uv:TEXCOORD0; float3 a:TEXCOORD1; float3 b:TEXCOORD2;
            float4 c:TEXCOORD3; float2 extra:TEXCOORD4;
            float3 d:TEXCOORD5; float3 e:TEXCOORD6; nointerpolation uint id:TEXCOORD7;
        };
        Varyings main(float4 a:POSITION, float4 b:NORMAL, float4 c:TEXCOORD0, float4 d:TEXCOORD1,
                      uint i:SV_InstanceID) {
            Varyings o;
            o.pos=camera+actor+poses[i]+tint[10]+rows[i];
            o.uv=a.xy; o.a=a.xyz; o.b=b.xyz; o.c=c; o.extra=d.zw;
            o.d=d.xyz; o.e=(a+b+c+d).xyz; o.id=i;
            return o;
        })";
    dx=disassemble(packed,"vs_5_0");
    CHECK(dx.find("dcl_output o1.xy\ndcl_output o1.zw\n")!=dx.npos);
    CHECK(apply_pattern(dx,outputs,{}) && apply_pattern(dx,inputs,{}));
    auto project=[&](const std::string &source) {
        return reflect(compile_hlsl(source,VK_SHADER_STAGE_VERTEX_BIT,error));
    };
    auto pair=project(packed);
    CHECK(pair.pairedUV==4 && pair.outputFormat[7]==VK_FORMAT_R32_UINT);
    CHECK(match_declarations(pair,{},vm.shader_predicates()).vertex==43);
    auto separate=packed;
    separate.insert(separate.find("float2 extra"),"noperspective ");
    auto unpaired=project(separate);
    CHECK(unpaired.stage && !unpaired.pairedUV && !match_declarations(unpaired,{},vm.shader_predicates()).vertex);
    // Use real compiled declarations, not only hand-filled Interface fields.
    std::string prepass=R"(
        cbuffer Camera : register(b0) {float4 camera[82];};
        cbuffer Actor : register(b1) {float4 actor[20];};
        cbuffer Poses : register(b2) {float4 poses[4091];};
        cbuffer Surface : register(b3) {float4 tint[14];};
        StructuredBuffer<float4> rows : register(t0);
        struct Out {
            float4 pos:SV_Position;
            float2 uv:TEXCOORD0; float3 a:TEXCOORD1; float3 b:TEXCOORD2;
            float4 c:TEXCOORD3; float3 d:TEXCOORD4; float3 e:TEXCOORD5; nointerpolation uint id:TEXCOORD6;
        };
        Out main(float3 a:POSITION, float2 b:TEXCOORD0, float3 c:NORMAL, float4 d:TANGENT,
                 float2 e:TEXCOORD2, float4 f:TEXCOORD4, float4 g:BLENDWEIGHT, uint4 h:BLENDINDICES,
                 uint i:SV_InstanceID) {
            Out o;
            o.pos=camera[81]+actor[19]+poses[i]+tint[13]+rows[i]+float4(a,1);
            o.uv=b+e; o.a=c; o.b=g.xyz; o.c=d+f; o.d=f.xyz; o.e=g.www; o.id=i+h.x+h.y+h.z+h.w;
            return o;
        })";
    auto compiled=project(prepass);
    CHECK(cross_ib_vertex(compiled)==CrossIBVertex::Prepass);
    auto legacyDX=disassemble(prepass,"vs_5_0");
    CHECK(legacyDX.find("dcl_constantbuffer CB2[4091], dynamicIndexed")!=legacyDX.npos);
    CHECK(legacyDX.find("dcl_constantbuffer CB3[14], immediateIndexed")!=legacyDX.npos);
    prepass.replace(prepass.find("tint[14]"),8,"tint[15]");
    CHECK(cross_ib_vertex(project(prepass))==CrossIBVertex::None);
    std::cout<<"DXBC and SPIR-V declarations match. Slot ranges and missing fields passed.\n";
}
