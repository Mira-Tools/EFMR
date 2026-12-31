#include "compiler.h"
#include "script/attachment_state.h"
#include "target.h"
#include "verified_shader.h"
#include <algorithm>
#include <iterator>
#include <sstream>

namespace ef::script {
namespace {
// Compiler options and anti-aliased lines mean nothing here. Every custom
// pass starts from the game's state, which is what merging asks for.
bool ignored_state(SV key) {
    constexpr SV names[]={"flags","blend_state_merge","depth_stencil_state_merge","rasterizer_state_merge",
                          "antialiased_line_enable","multisample_enable"};
    return std::find(std::begin(names),std::end(names),key)!=std::end(names);
}
bool default_state(SV key,SV value) {
    return (key=="sample_mask" && (value=="ffffffff" || value=="0xffffffff")) ||
           (key=="fill" && (value=="solid" || value=="d3d11_fill_solid")) || (key=="sampler" && value=="null");
}
}

bool graphics_state(SV key) {
    constexpr SV names[]={"cull","blend","alpha","mask","topology","depth_enable","sampler","scissor_enable",
                          "blend_factor","stencil_enable","depth_write_mask","depth_clip_enable","depth_func","front",
                          "back","alpha_to_coverage","sample_mask","fill","depth_bias","depth_bias_clamp",
                          "slope_scaled_depth_bias","stencil_read_mask","stencil_write_mask","stencil_front",
                          "stencil_back","stencil_ref"};
    for (SV family:{"mask[","blend[","alpha[","blend_factor["}) if (key.starts_with(family)) return true;
    return ignored_state(key) || std::find(std::begin(names),std::end(names),key)!=std::end(names);
}

namespace {
// Both reviewed point programs pass through the caller's clip position
// to a linear image, with a script-supplied destination offset. Do not
// generalize this to a shader with the same filename or just the same GS.
bool position_pass(const Section &section,const fs::path &root,const fs::path &dir) {
    const auto &lines=section.lines;
    if (lines.size()!=30 || !lower(lines[13]).starts_with("if ") || lower(lines[29])!="endif") return false;
    static constexpr SV keys[]={
        "gs","ps","hs","ds","topology","cull","scissor_enable","depth_enable","stencil_enable",
        "depth_clip_enable","blend","alpha","mask[0]","","run","o0",
        "local $saved_x0","local $saved_y0","local $saved_z0","local $saved_w0",
        "x0","y0","z0","w0","draw","x0","y0","z0","w0"
    };
    static constexpr SV states[]={"null","null","point_list","none","false","false","false","false",
        "add one zero","add one zero","15"};
    for (size_t i=0;i<std::size(keys);++i) {
        if (keys[i].empty()) continue;
        const auto [key,value]=pair_of(lines[i]);
        if (key!=keys[i] || value.empty()) return false;
        if (i>=2 && i<13 && lower(value)!=states[i-2]) return false;
        if (i==14 && lower(value)!="builtincommandlistunbindallrendertargets") return false;
    }
    const auto gs=asset(root,dir,pair_of(lines[0]).second);
    const auto ps=asset(root,dir,pair_of(lines[1]).second);
    constexpr std::array<unsigned char,32> flexGS{
        0x93,0xa8,0xb3,0xb6,0xe1,0xe3,0xdd,0xed,0x9c,0x17,0x36,0x7d,0xfa,0xb8,0x07,0xf9,
        0x02,0x26,0x9f,0x93,0x86,0x49,0xc5,0xb4,0x9d,0xa0,0xf0,0xc0,0x0b,0xbc,0x50,0x14};
    constexpr std::array<unsigned char,32> flexPS{
        0x65,0x8a,0xf3,0xa7,0xf4,0x94,0x3e,0xbb,0x48,0xcc,0x87,0xaf,0x86,0x79,0x75,0x01,
        0x44,0x39,0x51,0x2e,0x35,0xca,0x02,0xb1,0xb1,0x7b,0x38,0x6f,0x1b,0x9d,0x8f,0x69};
    constexpr std::array<unsigned char,32> stkGS{
        0x77,0x50,0x62,0x43,0x32,0xad,0x2a,0xb5,0xa5,0x21,0xb6,0xf6,0x46,0x74,0xc4,0x5f,
        0x37,0x22,0x24,0x06,0xac,0x99,0x87,0xb9,0xfb,0x6e,0xb5,0x9b,0x97,0x09,0x37,0x88};
    constexpr std::array<unsigned char,32> stkPS{
        0xbe,0x0d,0xce,0x78,0xd8,0x45,0x4c,0x7b,0x0b,0xa5,0xdb,0x82,0xc5,0x92,0x5a,0x27,
        0x2a,0xec,0x95,0x65,0xa4,0x56,0x8b,0x2f,0x74,0xaf,0xc0,0x29,0x19,0x46,0xe3,0xf2};
    return (verified_shader(gs,flexGS) && verified_shader(ps,flexPS)) ||
           (verified_shader(gs,stkGS) && verified_shader(ps,stkPS));
}

// A fixed-function override leaves the original shader pair in place.
// Require all four explicit values and no other state or output edits.
bool constant_blend(const GraphicsPass &pass,std::array<SV,4> &values) {
    if (pass.unsupported || pass.redirected || !pass.vertex.empty() || !pass.pixel.empty() ||
        pass.states.size()!=5) return false;
    bool equation=false;
    for (const auto &[key,value]:pass.states) {
        if (key=="blend") {
            std::istringstream in(value);
            string op,src,dst,extra;
            if (equation || !(in>>op>>src>>dst) || (in>>extra) || op!="add" ||
                src!="blend_factor" || dst!="inv_blend_factor") return false;
            equation=true;
            continue;
        }
        if (!key.starts_with("blend_factor[") || key.size()!=15 || key[14]!=']' ||
            key[13]<'0' || key[13]>'3' || value.empty()) return false;
        auto &slot=values[key[13]-'0'];
        if (!slot.empty()) return false;
        slot=value;
    }
    return equation;
}
}

void Compiler::graphics_pass(List &list,const Section &section,const fs::path &dir) {
    auto pass=std::make_shared<GraphicsPass>();
    const bool project=!native && list.code.empty() && !list.graphics && list.vertex.empty() &&
        list.pixel.empty() && list.shader.empty() && position_pass(section,root,dir);
    bool draws=false,unknown=false,colorless=false;
    for (const auto &line:section.lines) {
        auto [key,raw]=pair_of(line);
        auto value=lower(raw);
        if (key=="drawindexed" || key=="drawindexedinstanced" || key=="draw" || key=="drawinstanced" ||
            key=="drawindexedinstancedindirect" || key=="drawinstancedindirect") draws=true;
        if (key=="vs" || key=="ps") {
            // Without a pixel shader nothing reaches the colour targets.
            if (key=="ps" && value=="null") {
                colorless=true;
                continue;
            }
            auto &path=key=="vs"?list.vertex:list.pixel;
            if (value!="null") path=locate_file(dir,raw);
            if (path.empty() || value=="null") pass->unsupported=true;
        } else if (key=="hs" || key=="ds" || key=="gs") {
            if (value!="null" && !(key=="gs" && project)) pass->unsupported=true;
        } else if (key.starts_with("o[")) {
            pass->redirected=true;
            unknown=true;
        } else if (const int i=key=="od"?8:slot(key,"o",8);i>=0) {
            const auto bit=1u<<i;
            auto &target=pass->target;
            if ((target.references|target.unbound)&bit) unknown=true;
            if (value=="null" && i>0) {
                target.unbound|=bit;
                target.secondaryMask=true;
                continue;
            }
            pass->redirected=true;
            auto parsed=target_operand(value);
            if (i==0 && target.route==TargetRoute::Inherit) {
                target.route=parsed.route;
                target.viewport=parsed.viewport;
                target.uncached=parsed.uncached;
            } else if (parsed.route!=TargetRoute::Resource || parsed.viewport || parsed.uncached) unknown=true;
            if (i==8) target.depth=true;
            if (parsed.route==TargetRoute::Resource) target.references|=bit;
        } else if (graphics_state(key)) {
            if (value.empty() || ignored_state(key) || default_state(key,value)) continue;
            using enum GraphicsPass::Filter;
            if (key!="sampler") pass->states.emplace_back(key,value);
            else if (value=="linear_filter") pass->filter=Linear;
            else if (value=="point_filter") pass->filter=Point;
            else if (value=="anisotropic_filter") pass->filter=Anisotropic;
            else ++program.failures["unknown sampler "+value.substr(0,40)+" in "+section_site(section)];
            if (key=="scissor_enable" && (value=="false" || value=="0" || value=="no" || value=="off"))
                ++program.stats.scissorPasses;
        }
    }
    pass->vertex=list.vertex;pass->pixel=list.pixel;
    if (pass->redirected && (unknown || (pass->target.route!=TargetRoute::Resource &&
        (pass->target.route!=TargetRoute::BackBuffer || pass->target.references))))
        pass->target.route=TargetRoute::Unsupported;
    if (!pass->redirected && pass->target.unbound)
        disable_outputs(*pass,pass->target.unbound);
    if (colorless) disable_outputs(*pass,0xffu);
    if (project) {
        if (!pass->unsupported && pass->target.route==TargetRoute::Resource && pass->target.references==1 &&
            pass->target.viewport && pass->target.uncached) {
            pass->projectPosition=true;
            ++program.stats.projectionPasses;
        } else pass->unsupported=true;
    }
    std::array<SV,4> values{};
    if (constant_blend(*pass,values)) {
        try {
            std::array<Id,4> ids{};
            for (unsigned i=0;i<ids.size();++i) ids[i]=expression(values[i]);
            pass->blendExpressions=ids;
        } catch (const Fault &) {pass->unsupported=true;}
    }
    if (!pass->vertex.empty() || !pass->pixel.empty() || !pass->states.empty() || pass->unsupported || pass->redirected) {
        list.graphics=std::move(pass);
        if (draws) ++program.stats.graphicsPasses;
    }
}
} // namespace ef::script
