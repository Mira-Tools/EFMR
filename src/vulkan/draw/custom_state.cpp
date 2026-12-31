#include "custom_state.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <sstream>

namespace ef::vk {
namespace {
using SV=std::string_view;

bool without(SV &value,SV prefix) {
    if (!value.starts_with(prefix)) return false;
    value.remove_prefix(prefix.size());
    return true;
}
template<size_t N> int index_of(SV name,const SV (&names)[N]) {
    const auto it=std::find(std::begin(names),std::end(names),name);
    return it==std::end(names)?-1:int(it-std::begin(names));
}
bool boolean(SV value,VkBool32 &dest) {
    if (value=="true" || value=="1" || value=="yes" || value=="on") dest=VK_TRUE;
    else if (value=="false" || value=="0" || value=="no" || value=="off") dest=VK_FALSE;
    else return false;
    return true;
}
template<class T> bool number(SV value,T &dest) {
    if (value.starts_with('+')) value.remove_prefix(1);
    const auto end=value.data()+value.size();
    const auto [at,error]=std::from_chars(value.data(),end,dest);
    if (error!=std::errc{} || at!=end) return false;
    if constexpr (std::is_floating_point_v<T>) return std::isfinite(dest);
    return true;
}
// The DX11 loader reads every mask as hexadecimal.
bool hexadecimal(SV value,u32 &dest) {
    without(value,"0x");
    const auto end=value.data()+value.size();
    const auto [at,error]=std::from_chars(value.data(),end,dest,16);
    return error==std::errc{} && at==end;
}
bool compare(SV name,VkCompareOp &dest) {
    static constexpr SV names[]={"never","less","equal","less_equal","greater","not_equal","greater_equal","always"};
    without(name,"d3d11_comparison_");
    const int i=index_of(name,names);
    if (i<0) return false;
    dest=VkCompareOp(i);
    return true;
}
bool stencil(SV name,VkStencilOp &dest) {
    static constexpr SV names[]={"keep","zero","replace","incr_sat","decr_sat","invert","incr","decr"};
    without(name,"d3d11_stencil_op_");
    const int i=index_of(name,names);
    if (i<0) return false;
    dest=VkStencilOp(i);
    return true;
}
bool factor(SV name,VkBlendFactor &dest) {
    static constexpr SV names[]={"zero","one","src_color","inv_src_color","dest_color",
        "inv_dest_color","src_alpha","inv_src_alpha","dest_alpha","inv_dest_alpha","blend_factor","inv_blend_factor",
        "","","src_alpha_sat"};
    without(name,"d3d11_blend_");
    const int i=name.empty()?-1:index_of(name,names);
    if (i<0) return false; // The second source colour needs a program that writes one.
    dest=VkBlendFactor(i);
    return true;
}
bool constant(VkBlendFactor f) {
    return f==VK_BLEND_FACTOR_CONSTANT_COLOR || f==VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
}
bool words(const std::string &value,std::span<std::string> out) {
    std::istringstream in(value);
    for (auto &word:out) if (!(in>>word)) return false;
    std::string more;
    return !(in>>more);
}
bool equation(VkPipelineColorBlendAttachmentState &b,const std::string &value,bool alpha) {
    static constexpr SV names[]={"add","subtract","rev_subtract","min","max"};
    std::array<std::string,3> parts;
    if (!words(value,parts)) return false;
    SV name=parts[0];
    without(name,"d3d11_blend_op_");
    const int op=index_of(name,names);
    VkBlendFactor src{},dst{};
    if (op<0 || !factor(parts[1],src) || !factor(parts[2],dst)) return false;
    if (!b.blendEnable) {
        b.srcColorBlendFactor=b.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
        b.dstColorBlendFactor=b.dstAlphaBlendFactor=VK_BLEND_FACTOR_ZERO;
        b.colorBlendOp=b.alphaBlendOp=VK_BLEND_OP_ADD;
    }
    b.blendEnable=true;
    if (alpha) {b.alphaBlendOp=VkBlendOp(op);b.srcAlphaBlendFactor=src;b.dstAlphaBlendFactor=dst;}
    else {b.colorBlendOp=VkBlendOp(op);b.srcColorBlendFactor=src;b.dstColorBlendFactor=dst;}
    return true;
}
bool write_mask(SV value,VkColorComponentFlags &dest) {
    u32 mask{};
    if (!hexadecimal(value,mask)) return false;
    // 10 to 15 cannot be hexadecimal here. Older scripts for this runtime
    // mean decimal, and so does anybody who writes 15 for every channel.
    if (mask>15 && (!number(value,mask) || mask>15)) return false;
    dest=mask;
    return true;
}
// "mask" and "mask[2]" share one reader. The slot is -1 for every target.
std::optional<int> target_of(SV key,SV name) {
    if (!key.starts_with(name)) return {};
    key.remove_prefix(name.size());
    if (key.empty()) return -1;
    if (key.size()!=3 || key[0]!='[' || key[2]!=']' || key[1]<'0' || key[1]>'7') return {};
    return key[1]-'0';
}
}

bool CustomState::apply(VkGraphicsPipelineCreateInfo &info,const GraphicsPass &pass,const Interface &ps,
                        const VkPhysicalDeviceFeatures &features,bool present) {
    auto dynamic=[&](VkDynamicState state) {
        const auto *d=info.pDynamicState;
        if (d) for (u32 i=0;i<d->dynamicStateCount;++i) if (d->pDynamicStates[i]==state) return true;
        return false;
    };
    rejected="target";
    if (!info.pRasterizationState || (!present && pass.redirected) || pass.unsupported) return false;
    raster=*info.pRasterizationState;
    info.pRasterizationState=&raster;
    if (info.pDepthStencilState) {depth=*info.pDepthStencilState;info.pDepthStencilState=&depth;}
    if (info.pMultisampleState) {samples=*info.pMultisampleState;info.pMultisampleState=&samples;}
    if (info.pColorBlendState) {
        blend=*info.pColorBlendState;
        if (blend.attachmentCount) colors.assign(blend.pAttachments,blend.pAttachments+blend.attachmentCount);
        blend.pAttachments=colors.data();
        info.pColorBlendState=&blend;
    }
    std::array<float,4> color{};
    bool colored=false;
    const auto each=[&](int slot,auto edit) {
        for (size_t i=0;i<colors.size();++i) if ((slot<0 || slot==int(i)) && !edit(colors[i])) return false;
        return true;
    };
    const auto one=[&](const std::string &key,const std::string &value) {
        if (key=="topology") {
            static constexpr SV names[]={"point_list","line_list","line_strip","triangle_list","triangle_strip"};
            if (dynamic(VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY) || !info.pInputAssemblyState) return false;
            SV name=value;
            without(name,"d3d11_primitive_topology_");
            const int i=index_of(name,names);
            // A point needs a program that writes its size.
            if (i<1) return false;
            assembly=*info.pInputAssemblyState;
            assembly.topology=VkPrimitiveTopology(i);
            const bool strip=i==2 || i==4;
            // D3D11 always cuts an indexed strip at the largest index.
            if (!present && !dynamic(VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE)) assembly.primitiveRestartEnable=strip;
            info.pInputAssemblyState=&assembly;
            return true;
        }
        if (key=="cull") {
            static constexpr SV names[]={"none","front","back"};
            SV name=value;
            without(name,"d3d11_cull_");
            const int i=index_of(name,names);
            if (dynamic(VK_DYNAMIC_STATE_CULL_MODE) || i<0) return false;
            raster.cullMode=VkCullModeFlags(i); // the bits have the same order
            return true;
        }
        if (key=="front") {
            if (dynamic(VK_DYNAMIC_STATE_FRONT_FACE)) return false;
            if (value=="clockwise") raster.frontFace=VK_FRONT_FACE_CLOCKWISE;
            else if (value=="counterclockwise") raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;
            else return false;
            return true;
        }
        if (key=="fill") {
            if (value!="wireframe" && value!="d3d11_fill_wireframe") return false;
            if (!features.fillModeNonSolid || dynamic(VK_DYNAMIC_STATE_POLYGON_MODE_EXT)) return false;
            raster.polygonMode=VK_POLYGON_MODE_LINE;
            return true;
        }
        if (key=="depth_clip_enable") {
            VkBool32 clip{};
            if (!boolean(value,clip) || dynamic(VK_DYNAMIC_STATE_DEPTH_CLAMP_ENABLE_EXT)) return false;
            // Nothing in front of the window has a depth range to leave.
            if (!clip && !features.depthClamp && !present) return false;
            raster.depthClampEnable=!clip && features.depthClamp;
            return true;
        }
        if (key=="depth_bias" || key=="depth_bias_clamp" || key=="slope_scaled_depth_bias") {
            float bias{};
            if (dynamic(VK_DYNAMIC_STATE_DEPTH_BIAS) || dynamic(VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE) ||
                !number(SV(value),bias)) return false;
            if (key=="depth_bias_clamp" && bias!=0 && !features.depthBiasClamp) return false;
            if (!raster.depthBiasEnable) raster.depthBiasConstantFactor=raster.depthBiasClamp=raster.depthBiasSlopeFactor=0;
            (key=="depth_bias"?raster.depthBiasConstantFactor:key=="depth_bias_clamp"?raster.depthBiasClamp:
                raster.depthBiasSlopeFactor)=bias;
            raster.depthBiasEnable=raster.depthBiasConstantFactor!=0 || raster.depthBiasSlopeFactor!=0;
            return true;
        }
        if (key=="scissor_enable") {
            // The caller sets the rectangle, which is dynamic state.
            VkBool32 enabled{};
            if (!boolean(value,enabled)) return false;
            wholeTarget=!enabled && !present;
            return true;
        }
        if (key=="depth_enable")
            return !dynamic(VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE) && boolean(value,depth.depthTestEnable);
        if (key=="depth_write_mask") {
            SV name=value;
            without(name,"d3d11_depth_write_mask_");
            if (dynamic(VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE) || (name!="zero" && name!="all")) return false;
            depth.depthWriteEnable=name=="all";
            return true;
        }
        if (key=="depth_func") return !dynamic(VK_DYNAMIC_STATE_DEPTH_COMPARE_OP) && compare(value,depth.depthCompareOp);
        if (key=="stencil_enable")
            return !dynamic(VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE) && boolean(value,depth.stencilTestEnable);
        if (key=="stencil_read_mask" || key=="stencil_write_mask") {
            const bool read=key=="stencil_read_mask";
            u32 mask{};
            if (dynamic(read?VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK:VK_DYNAMIC_STATE_STENCIL_WRITE_MASK) ||
                !hexadecimal(value,mask)) return false;
            for (auto *face:{&depth.front,&depth.back}) (read?face->compareMask:face->writeMask)=mask;
            return true;
        }
        if (key=="stencil_ref") {
            int reference{};
            if (dynamic(VK_DYNAMIC_STATE_STENCIL_REFERENCE) || !number(SV(value),reference)) return false;
            depth.front.reference=depth.back.reference=u32(reference);
            return true;
        }
        if (key=="stencil_front" || key=="stencil_back") {
            // Comparison, then pass, depth failure and stencil failure.
            std::array<std::string,4> parts;
            auto &face=key=="stencil_front"?depth.front:depth.back;
            return !dynamic(VK_DYNAMIC_STATE_STENCIL_OP) && words(value,parts) && compare(parts[0],face.compareOp) &&
                stencil(parts[1],face.passOp) && stencil(parts[2],face.depthFailOp) && stencil(parts[3],face.failOp);
        }
        if (key=="alpha_to_coverage")
            return !dynamic(VK_DYNAMIC_STATE_ALPHA_TO_COVERAGE_ENABLE_EXT) && boolean(value,samples.alphaToCoverageEnable);
        if (key=="sample_mask") {
            if (!info.pMultisampleState || samples.rasterizationSamples>VK_SAMPLE_COUNT_32_BIT ||
                dynamic(VK_DYNAMIC_STATE_SAMPLE_MASK_EXT) || !hexadecimal(value,coverage)) return false;
            samples.pSampleMask=&coverage;
            return true;
        }
        if (const auto alpha=target_of(key,"alpha"),slot=alpha?alpha:target_of(key,"blend");slot) {
            if (dynamic(VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT) || dynamic(VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT) ||
                blend.logicOpEnable) return false;
            return each(*slot,[&](auto &target) {
                if (alpha || value!="disable") return equation(target,value,alpha.has_value());
                target.blendEnable=false;
                return true;
            });
        }
        if (const auto slot=target_of(key,"mask")) {
            VkColorComponentFlags mask{};
            if (dynamic(VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT) || !write_mask(value,mask)) return false;
            return each(*slot,[&](auto &target){target.colorWriteMask=mask;return true;});
        }
        if (const auto component=target_of(key,"blend_factor");component && *component>=0 && *component<4) {
            colored=true;
            return number(SV(value),color[*component]);
        }
        return false;
    };
    // An entry for one target overrides the one for all of them, wherever
    // the author put it.
    for (const bool indexed:{false,true}) for (const auto &[key,value]:pass.states)
        if ((key.back()==']')==indexed && !one(key,value)) {rejected=key;return false;}
    // The DX11 constant defaults to zero. Without a constant factor the
    // value has no effect, and the game's own setting stays as it is.
    for (const auto &c:colors) if (c.blendEnable)
        for (auto f:{c.srcColorBlendFactor,c.dstColorBlendFactor,c.srcAlphaBlendFactor,c.dstAlphaBlendFactor})
            colored|=constant(f) && std::any_of(pass.states.begin(),pass.states.end(),[](const auto &state) {
                return state.first.starts_with("blend") || state.first.starts_with("alpha");
            });
    if (colored) {
        if (dynamic(VK_DYNAMIC_STATE_BLEND_CONSTANTS)) constants=color;
        else std::copy(color.begin(),color.end(),blend.blendConstants);
    }
    if (wholeTarget && !dynamic(VK_DYNAMIC_STATE_SCISSOR) && !dynamic(VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT)) {
        rejected="scissor_enable";
        if (!info.pViewportState || info.pViewportState->scissorCount!=1) return false;
        view=*info.pViewportState;
        view.pScissors=&unclipped;
        info.pViewportState=&view;
        wholeTarget=false;
    }
    // No depth attachment is bound in front of the window. D3D11 passes
    // both tests then.
    if (present) depth.depthTestEnable=depth.depthWriteEnable=depth.stencilTestEnable=false;
    rejected="outputs";
    for (size_t i=0;i<colors.size();++i) {
        const auto &a=colors[i],&b=colors[0];
        if (!features.independentBlend && (a.colorWriteMask!=b.colorWriteMask || a.blendEnable!=b.blendEnable ||
            a.colorBlendOp!=b.colorBlendOp || a.alphaBlendOp!=b.alphaBlendOp ||
            a.srcColorBlendFactor!=b.srcColorBlendFactor || a.dstColorBlendFactor!=b.dstColorBlendFactor ||
            a.srcAlphaBlendFactor!=b.srcAlphaBlendFactor || a.dstAlphaBlendFactor!=b.dstAlphaBlendFactor)) return false;
        if (pass.pixel.empty() || !a.colorWriteMask) continue;
        if (i>=ps.outputFormat.size() || !ps.outputFormat[i]) return false;
    }
    return true;
}
} // namespace ef::vk
