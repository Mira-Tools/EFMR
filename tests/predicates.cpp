#include "script/scripts.h"
#include "shader/predicates.h"
#include "shader/regex.h"
#include <algorithm>
#include <fstream>
#include <iostream>

#define CHECK(x) do {if (!(x)) {std::cerr<<"Failed at "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
using namespace ef;
static int vertex_filters(const std::filesystem::path &root);
int main() {
    {
        Interface vs;
        vs.stage=VK_SHADER_STAGE_VERTEX_BIT;
        vs.position=vs.instanceIndex=true;
        for (auto rows:{82u,20u,4091u,14u}) {
            const auto i=u32(vs.cb.size());
            vs.cb.push_back({0,i,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,16*rows,0});
            vs.cb.back().indexed=i==2;
        }
        vs.t.push_back({1,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,0,16});
        vs.t[0].readOnly=true;
        constexpr auto f2=VK_FORMAT_R32G32_SFLOAT,f3=VK_FORMAT_R32G32B32_SFLOAT,f4=VK_FORMAT_R32G32B32A32_SFLOAT;
        vs.inputFormat={f3,f2,f3,f4,f2,f4,f4,VK_FORMAT_R32G32B32A32_UINT};
        vs.outputFormat={f2,f3,f3,f4,f3,f3,VK_FORMAT_R32_UINT};
        CHECK(cross_ib_vertex(vs)==CrossIBVertex::Prepass);
        ShaderPredicate observer{};
        observer.vertex=true;
        observer.commands.before=1;
        auto hit=match_declarations(vs,{},std::span(&observer,1));
        CHECK(hit.vertex==1 && hit.implicitVertexFilter);
        observer.filter=1.f;
        hit=match_declarations(vs,{},std::span(&observer,1));
        CHECK(hit.vertex==1 && !hit.implicitVertexFilter);
        vs.cb[3].size=15*16;
        CHECK(cross_ib_vertex(vs)==CrossIBVertex::None);
        vs.cb[3].size=16*16;
        CHECK(cross_ib_vertex(vs)==CrossIBVertex::Outline);
        vs.cb[2].indexed=false;
        CHECK(cross_ib_vertex(vs)==CrossIBVertex::None);
        vs.cb[2].indexed=true;
        vs.inputFormat[7]=f4;
        CHECK(cross_ib_vertex(vs)==CrossIBVertex::None);
        vs.inputFormat[7]=VK_FORMAT_R32G32B32A32_UINT;
        vs.t[0].readOnly=false;
        CHECK(cross_ib_vertex(vs)==CrossIBVertex::None);
    }
    const auto root=std::filesystem::path("predicate-case/Mods");
    std::filesystem::create_directories(root);
    std::ofstream(root/"mods.ini")<<R"(namespace=Predicate
[Constants]
global $order = 0
global $ok = 0
[ShaderRegexZPixel]
shader_model=ps_5_0
filter_index=83
$order=$order*10+3
post $order=$order*10+6
[ShaderRegexZPixel.Pattern]
dcl_output o1\.xyzw\n
[ShaderRegexPre]
shader_model=vs_5_0
filter_index=17
$order=$order*10+1
post $order=$order*10+4
[ShaderRegexAPixel]
shader_model=ps_5_0
filter_index=82
$order=$order*10+2
post $order=$order*10+5
[ShaderRegexAPixel.Pattern]
dcl_resource_texture2d [^\n]* t0\n
[ShaderRegexAPixel.Pattern1]
dcl_output o0\.xyzw\n
[ShaderRegexReplacement]
shader_model=ps_5_0
$order=99
[ShaderRegexReplacement.Pattern]
dcl_output o0\.xyzw\n
[ShaderRegexReplacement.Pattern.Replace]
discard_z r0.x\n
[ShaderRegexBroken]
shader_model=ps_5_0
$order=100
[ShaderRegexBroken.Pattern]
(dcl_output
[ShaderRegexTexture]
shader_model=ps_5_0
$sample=10
[ShaderRegexTexture.Pattern]
\A(?:(?!\h*sample\w*\(texture2d\)\((?:float,?){4}\)\h[ro]\d+\.[xyzw]{3,4},\hv\d+\.\w+,\ht(?:\d|1\d|2[0-3])\.)[^\n]*\n)*?\h*sample\w*\(texture2d\)\((?:float,?){4}\)\h[ro]\d+\.[xyzw]{3,4},\hv\d+\.\w+,\ht0\.
[TextureOverrideTarget]
hash=12345678
match_index_count=100
if $order == 123 && vs == 17 && ps == 82
    $ok=1
    handling=skip
endif
)";
    Scripts vm;
    vm.load(root);
    CHECK(vm.stats().shaderPredicates==5 && vm.stats().unsupportedRegex==1);
    Interface vs{},ps{};
    vs.stage=VK_SHADER_STAGE_VERTEX_BIT;
    ps.stage=VK_SHADER_STAGE_FRAGMENT_BIT;
    ps.t.push_back({0,8,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,0,0,false,true});
    ps.outputFormat[1]=VK_FORMAT_R32G32B32A32_SFLOAT;
    auto partial=match_declarations(vs,ps,vm.shader_predicates());
    CHECK(partial.commands.size()==2 && partial.pixel==83);
    ps.outputFormat[0]=VK_FORMAT_R32G32B32A32_SFLOAT;
    auto matched=match_declarations(vs,ps,vm.shader_predicates());
    CHECK(matched.commands.size()==3 && matched.vertex==17 && matched.pixel==82);
    Input draw{0x12345678,100};
    draw.shaderCommands=matched.commands;
    draw.vertexFilter=*matched.vertex;
    draw.pixelFilter=*matched.pixel;
    auto out=vm.execute(draw);
    CHECK(out.matched && out.skip && !out.failed && vm.value("$\\predicate\\ok")==1);
    CHECK(vm.value("$\\predicate\\order")==123456);
    CHECK(!vm.stats().errors);
    // A declaration hook can run independently. It still gets both phases
    // in vertex/pixel order when there is no readable geometry selector.
    vm.load(root);
    auto standalone=match_declarations(vs,ps,vm.pipeline_predicates());
    CHECK(standalone.commands.size()==3);
    Input unbound{};
    unbound.vertices=3;
    unbound.shaderCommands=standalone.commands;
    auto plain=vm.execute(unbound);
    CHECK(plain.matched && !plain.failed && !plain.skip && plain.draws.empty());
    CHECK(vm.value("$\\predicate\\order")==123456 && vm.value("$\\predicate\\ok")==0);
    std::string error;
    auto code=compile_hlsl(R"(
        Texture2D<float4> Image : register(t0);
        SamplerState S : register(s0);
        float4 main(float2 uv:TEXCOORD0):SV_Target {return Image.Sample(S,uv);}
    )",VK_SHADER_STAGE_FRAGMENT_BIT,error);
    CHECK(!code.empty());
    auto reflected=reflect(code);
    auto samples=direct_samples(code,reflected);
    CHECK(samples.size()==1 && samples[0].channels==4 && samples[0].slot==0);
    auto linked=match_declarations(vs,ps,vm.shader_predicates(),samples);
    CHECK(linked.commands.size()==4);
    samples.insert(samples.begin(),{3,1});
    CHECK(match_declarations(vs,ps,vm.shader_predicates(),samples).commands.size()==4);
    samples.front().channels=3;
    CHECK(match_declarations(vs,ps,vm.shader_predicates(),samples).commands.size()==3);
    samples.front().channels=0;
    CHECK(match_declarations(vs,ps,vm.shader_predicates(),samples).commands.size()==3);
    return vertex_filters(root);
}

static int vertex_filters(const std::filesystem::path &root) {
    // A last-output condition must not also match an earlier varying of
    // the same width. Keep the dynamic palette, material and effect gates.
    std::ofstream(root/"mods.ini")<<R"ini([ShaderRegexShort]
shader_model=vs_5_0
filter_index=31
[ShaderRegexShort.Pattern]
(?s)dcl_constantbuffer CB2\[4\d{3}\], dynamicIndexed\n.*?dcl_constantbuffer CB3\[11\], immediateIndexed\n.*?dcl_output o(?:6|7)\.x\ndcl_temps \d+\n
[ShaderRegexLong]
shader_model=vs_5_0
filter_index=32
[ShaderRegexLong.Pattern]
(?s)dcl_constantbuffer CB2\[4\d{3}\], dynamicIndexed\n.*?dcl_constantbuffer CB3\[11\], immediateIndexed\n.*?dcl_output o(?:9|10)\.[xyzw]+\ndcl_temps \d+\n
[ShaderRegexEdge]
shader_model=vs_5_0
filter_index=33
[ShaderRegexEdge.Pattern]
(?s)dcl_constantbuffer CB2\[4\d{3}\], dynamicIndexed\n.*?dcl_constantbuffer CB3\[1[4-6]\], immediateIndexed\n.*?dcl_output o7\.x\ndcl_temps \d+\n
[ShaderRegexEffect]
shader_model=vs_5_0
filter_index=34
[ShaderRegexEffect.Pattern]
dcl_constantbuffer CB2\[4\d{3}\], dynamicIndexed\n(?:dcl_[^\n]*\n)*?(?:dcl_resource_structured t0, 16\n|dcl_constantbuffer CB[34]\[4\d{3}\], dynamicIndexed\n)(?:dcl_[^\n]*\n)*?dcl_input v2\.xyzw\n(?:dcl_[^\n]*\n)*?dcl_input v3\.xyzw\n
[ShaderRegexFixedCount]
shader_model=vs_5_0
filter_index=35
[ShaderRegexFixedCount.Pattern]
(?s)dcl_constantbuffer CB2\[4\d{3}\], dynamicIndexed\n.*?dcl_output o7\.x\ndcl_temps 2\n
[ShaderRegexNoOutputs]
shader_model=vs_5_0
filter_index=36
[ShaderRegexNoOutputs.Pattern]
dcl_input v2\.xyzw\ndcl_temps \d+\n
[ShaderRegexWrongStage]
shader_model=ps_5_0
filter_index=37
[ShaderRegexWrongStage.Pattern]
dcl_input v2\.xyzw\n
)ini";
    Scripts vm;
    vm.load(root);
    CHECK(vm.stats().shaderPredicates==4 && vm.stats().unsupportedRegex==3);
    CHECK(vm.pipeline_predicates().empty());
    Interface vs{};
    vs.stage=VK_SHADER_STAGE_VERTEX_BIT;
    vs.position=true;
    vs.cb.resize(4);
    for (auto &r:vs.cb) r.size=16;
    vs.cb[2].size=4091*16;vs.cb[2].indexed=true;
    vs.cb[3].size=11*16;
    auto filter=[&]{return match_declarations(vs,{},vm.shader_predicates()).vertex;};
    std::fill_n(vs.outputFormat.begin(),6,VK_FORMAT_R32_SFLOAT);
    CHECK(filter()==31);
    vs.outputFormat[6]=VK_FORMAT_R32_UINT;
    CHECK(filter()==31);
    vs.outputFormat[7]=VK_FORMAT_R32G32_SFLOAT;
    CHECK(!filter());
    vs.outputFormat[8]=VK_FORMAT_R32G32B32_SFLOAT;
    CHECK(filter()==32);
    vs.outputFormat[9]=VK_FORMAT_R32G32B32A32_SFLOAT;
    CHECK(filter()==32);
    vs.outputFormat[10]=VK_FORMAT_R16_SFLOAT;
    CHECK(!filter());
    std::fill(vs.outputFormat.begin()+7,vs.outputFormat.end(),VK_FORMAT_UNDEFINED);
    vs.cb[3].size=14*16;
    CHECK(filter()==33);
    vs.cb[3].indexed=true;
    CHECK(!filter());
    vs.cb[3].indexed=false;
    vs.cb[2].indexed=false;
    CHECK(!filter());
    vs.cb[2].indexed=true;
    vs.cb[2].size=3999*16;
    CHECK(!filter());
    vs.cb[2].size=4091*16;
    vs.cb[3].size=8*16;
    vs.t.push_back({0,32,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,0,16});
    vs.inputFormat[2]=vs.inputFormat[3]=VK_FORMAT_R32G32B32A32_SFLOAT;
    CHECK(!filter());
    vs.t[0].readOnly=true;
    CHECK(filter()==34);
    vs.inputFormat[2]=VK_FORMAT_R32G32B32_SFLOAT;
    CHECK(!filter());
    vs.inputFormat[2]=VK_FORMAT_R32G32B32A32_SFLOAT;
    vs.t[0].stride=12;
    CHECK(!filter());
    vs.cb[3]=vs.cb[2];
    CHECK(filter()==34);
    vs.complexIO=true;
    CHECK(!filter());
    vs.complexIO=false;vs.position=false;
    CHECK(!filter());

    // Reuse declaration and expression IDs across both hits and misses.
    // A substitution must still run after a positive predicate.
    std::string subject="vs_5_0\ndcl_output o1.x\n";
    const std::string scalar=R"(dcl_output o1\.x\n)";
    CHECK(apply_pattern(subject,scalar,{}));
    CHECK(apply_pattern(subject,scalar,"dcl_output o2.x\n"));
    CHECK(subject=="vs_5_0\ndcl_output o2.x\n" && !apply_pattern(subject,scalar,{}));
    for (int i=0;i<70;++i) {
        subject="vs_5_0\ndcl_output o"+std::to_string(i)+".x\n";
        CHECK(apply_pattern(subject,scalar,{})==(i==1));
    }
    subject="ps_5_0\ndcl_output o1.x\n";
    for (int i=0;i<260;++i) {
        const bool hit=i%3==0;
        const auto pattern=scalar+"(?#"+std::to_string(i)+")"+(hit?"":"extra");
        CHECK(apply_pattern(subject,pattern,{})==hit);
        CHECK(apply_pattern(subject,pattern,{})==hit);
    }
    return 0;
}
