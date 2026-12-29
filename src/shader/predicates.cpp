#include "predicates.h"
#include "regex.h"
#include <algorithm>

namespace ef {
namespace {
std::string_view components(VkFormat format) {
    switch (format) {
    case VK_FORMAT_R32_SFLOAT:case VK_FORMAT_R32_UINT:case VK_FORMAT_R32_SINT:return "x";
    case VK_FORMAT_R32G32_SFLOAT:case VK_FORMAT_R32G32_UINT:case VK_FORMAT_R32G32_SINT:return "xy";
    case VK_FORMAT_R32G32B32_SFLOAT:case VK_FORMAT_R32G32B32_UINT:case VK_FORMAT_R32G32B32_SINT:return "xyz";
    case VK_FORMAT_R32G32B32A32_SFLOAT:case VK_FORMAT_R32G32B32A32_UINT:case VK_FORMAT_R32G32B32A32_SINT:return "xyzw";
    default:return {};
    }
}

bool matches(const Interface &s,const VertexSignature &pattern) {
    if (s.stage!=VK_SHADER_STAGE_VERTEX_BIT || !s.position || !s.instanceIndex || s.complexIO ||
        s.cb.empty() || s.cb.size()<pattern.indexed.size() ||
        (!pattern.allowMore && s.cb.size()!=pattern.indexed.size()) || s.t.empty()) return false;
    const auto &first=s.t.front();
    if (first.type!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || !first.stride || first.descriptors!=1 || !first.readOnly)
        return false;
    for (size_t i=0;i<s.cb.size();++i) {
        if (!s.cb[i].size || s.cb[i].descriptors!=1) return false;
        if (i<pattern.indexed.size() && pattern.indexed[i]!=s.cb[i].indexed) return false;
    }
    if (std::none_of(s.inputFormat.begin(),s.inputFormat.end(),[](auto f){return !components(f).empty();}))
        return false;
    if (pattern.widths.size()>s.outputFormat.size()) return false;
    for (size_t i=0;i<s.outputFormat.size();++i) {
        if (i<pattern.widths.size()) {
            if (components(s.outputFormat[i]).size()!=pattern.widths[i]) return false;
        } else if (s.outputFormat[i]!=VK_FORMAT_UNDEFINED) return false;
    }
    return true;
}

}

CrossIBVertex cross_ib_vertex(const Interface &s) {
    using enum CrossIBVertex;
    if (s.stage!=VK_SHADER_STAGE_VERTEX_BIT || !s.position || !s.instanceIndex ||
        s.complexIO || s.cb.size()!=4 || s.t.empty() || s.t.size()>2) return None;
    const auto &t=s.t.front();
    if (!t.readOnly || t.stride!=16 || t.type!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
        t.descriptors!=1) return None;
    auto block=[&](unsigned index,u32 rows,bool dynamic) {
        const auto &r=s.cb[index];
        return r.type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && r.descriptors==1 &&
            r.size==rows*16 && r.indexed==dynamic;
    };
    if (!block(0,82,false)) return None;
    // Each digit denotes a float vector width. The last input carries
    // four uint bone indices and the last output a single uint instance.
    auto formats=[](const auto &slots,std::string_view fields) {
        for (size_t i=0;i<slots.size();++i) {
            auto expected=VK_FORMAT_UNDEFINED;
            if (i<fields.size()) switch(fields[i]) {
            case '2':expected=VK_FORMAT_R32G32_SFLOAT;break;
            case '3':expected=VK_FORMAT_R32G32B32_SFLOAT;break;
            case '4':expected=VK_FORMAT_R32G32B32A32_SFLOAT;break;
            case 'i':expected=VK_FORMAT_R32G32B32A32_UINT;break;
            case 'u':expected=VK_FORMAT_R32_UINT;break;
            default:return false;
            }
            if (slots[i]!=expected) return false;
        }
        return fields.size()<=slots.size();
    };
    auto io=[&](std::string_view inputs,std::string_view outputs,unsigned paired=0) {
        return s.pairedUV==paired && formats(s.inputFormat,inputs) && formats(s.outputFormat,outputs);
    };
    if (s.t.size()==2) {
        const auto &extra=s.t[1];
        if (block(1,20,false) && block(2,4091,true) && block(3,14,false) &&
            io("32342244i","2334233u",4) && extra.float2D() && extra.descriptors==1 &&
            (extra.type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
             (extra.type==VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE &&
              std::count_if(s.bindings.begin(),s.bindings.end(),[](const auto &r) {
                  return r.type==VK_DESCRIPTOR_TYPE_SAMPLER && r.descriptors==1;
              })==1))) return TexturedPrepass;
        return None;
    }
    if (block(1,4091,true) && block(2,4,false) && block(3,11,false)) {
        if (io("32344i","23333u")) return Pose;
        if (io("323244i","233233u",3)) return PairedPose;
        return None;
    }
    if (!block(1,20,false) || !block(2,4091,true)) return None;
    if (block(3,11,false)) {
        if (io("323444i","233433u")) return CompactPrepass;
        if (io("32344334i","23343333u")) return Material;
        if (io("323443344i","233433343u")) return WideMaterial;
        if (io("3234244i","2334233u",4)) return PairedPrepass;
        if (io("323424334i","233423333u",4)) return PairedMaterial;
        if (io("3234243344i","2334233343u",4)) return PairedWideMaterial;
    }
    if (block(3,16,false) && io("32342244i","2334233u",4)) return PairedOutline;
    if (io("3234244i","233433u")) {
        if (block(3,14,false)) return Prepass;
        if (block(3,16,false)) return Outline;
    }
    return None;
}

bool translucent_lighting(const Interface &vs,const Interface &ps) {
    if (ps.stage!=VK_SHADER_STAGE_FRAGMENT_BIT || !ps.uv0 || !ps.color0 || ps.complexIO ||
        (ps.outputs!=1 && ps.outputs!=3) || vs.outputFormat[0]!=VK_FORMAT_R32G32_SFLOAT) return false;
    // The two skinned forward passes export different varyings before the
    // final scalar. Outlines and depth-only passes use shorter interfaces.
    static const VertexSignature cloth{{2,3,3,4,3,3,3,3,1},{},true};
    static const VertexSignature skin{{2,3,3,4,3,3,3,4,3,1},{},true};
    return matches(vs,cloth) || matches(vs,skin);
}

bool translucent_shadow(const Interface &vs,const Interface &ps) {
    // The camera depth pass can expose identical varyings. The light pass
    // indexes its instances through CB1 and reads a fixed transform in CB2.
    static const VertexSignature signature{{2,3,3,3,3,1},{false,true,false},true};
    return !ps.outputs && !ps.complexIO && vs.outputFormat[0]==VK_FORMAT_R32G32_SFLOAT &&
        vs.outputFormat[5]==VK_FORMAT_R32_UINT && matches(vs,signature);
}

static bool matches_fade(const Interface &ps,FadeRule::Scope guard) {
    if (!ps.cameraFade || ps.stage!=VK_SHADER_STAGE_FRAGMENT_BIT || ps.complexIO) return false;
    if (guard==FadeRule::Depth) return ps.outputs==0;
    if (ps.outputs!=1 || ps.cb.empty()) return false;
    if (guard==FadeRule::Volume) return ps.sampled3D;
    if (!ps.color0) return false;
    if (guard==FadeRule::Flat) return ps.flatInput;
    return ps.linearXYZ && ps.fragCoord && std::any_of(ps.t.begin(),ps.t.end(),[](const auto &r) {
        return r.type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER && r.stride && r.readOnly;
    });
}

bool fade_family(const Interface &ps) {
    return matches_fade(ps,FadeRule::Depth) || matches_fade(ps,FadeRule::Flat) ||
           matches_fade(ps,FadeRule::Structured);
}

// Expose only the declaration evidence available from reflection. A
// missing declaration must never be inferred from a neighbouring slot.
std::string shader_declarations(const Interface &s,bool pixelInputs,std::span<const u32> code) {
    std::string text=s.stage==VK_SHADER_STAGE_VERTEX_BIT?"vs_5_0\n":"ps_5_0\n";
    for (u32 i=0;i<s.cb.size();++i) {
        auto &r=s.cb[i];
        if (!r.size || r.descriptors!=1) continue;
        text+="dcl_constantbuffer CB"+std::to_string(i)+"["+std::to_string((r.size+15)/16)+"], ";
        text+=r.indexed?"dynamicIndexed\n":"immediateIndexed\n";
    }
    for (u32 i=0;i<s.t.size();++i) {
        auto &r=s.t[i];
        if (r.descriptors!=1) continue;
        if (r.type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
            if (r.stride && r.readOnly)
                text+="dcl_resource_structured t"+std::to_string(i)+", "+std::to_string(r.stride)+"\n";
            continue;
        }
        // A multisample declaration also requires the sample count. SPIR-V
        // only distinguishes single-sample from multisample here.
        static constexpr std::string_view resources[]={"","buffer","texture1d","texture1darray","texture2d",
            "texture2darray","","","texture3d","texturecube","texturecubearray"};
        const auto dim=r.dimension();
        if (dim>=std::size(resources) || resources[dim].empty()) continue;
        text+="dcl_resource_";
        text+=resources[dim];
        text+=r.uintImage?" (uint,uint,uint,uint) t":r.sintImage?" (sint,sint,sint,sint) t":" (float,float,float,float) t";
        text+=std::to_string(i)+"\n";
    }
    if (pixelInputs && !code.empty()) {
        auto declarations=pixel_inputs(s,code);
        if (!declarations) return {};
        text+=*declarations;
    } else if (pixelInputs && s.stage==VK_SHADER_STAGE_FRAGMENT_BIT && !s.complexIO) {
        for (u32 i=0;i<s.inputFormat.size();++i) {
            auto f=s.inputFormat[i];
            if (f!=VK_FORMAT_R32G32_SFLOAT && f!=VK_FORMAT_R32G32B32A32_SFLOAT) continue;
            text+="dcl_input_ps linear v"+std::to_string(i+1)+"."+std::string(components(f))+"\n";
        }
    }
    if (s.stage==VK_SHADER_STAGE_FRAGMENT_BIT && !s.complexIO)
        for (u32 i=0;i<s.outputFormat.size();++i) {
            const auto mask=components(s.outputFormat[i]);
            if (!mask.empty()) text+="dcl_output o"+std::to_string(i)+"."+std::string(mask)+"\n";
        }
    return text;
}

static std::string vertex_declarations(const Interface &vs,bool projectUV=false) {
    if (!vs.position || vs.complexIO) return {};
    auto result=shader_declarations(vs);
    for (u32 i=0;i<vs.inputFormat.size();++i) {
        auto width=components(vs.inputFormat[i]);
        if (width.empty() && vs.inputFormat[i]!=VK_FORMAT_UNDEFINED) return {};
        if (!width.empty()) result+="dcl_input v"+std::to_string(i)+"."+std::string(width)+"\n";
    }
    result+="dcl_output_siv o0.xyzw, position\n";
    const auto paired=projectUV?vs.pairedUV:0;
    for (u32 i=0;i<vs.outputFormat.size();++i) {
        if (paired && i==paired) continue;
        auto width=components(vs.outputFormat[i]);
        if (width.empty() && vs.outputFormat[i]!=VK_FORMAT_UNDEFINED) return {};
        const auto slot=paired && i>paired?i:i+1;
        if (!width.empty()) result+="dcl_output o"+std::to_string(slot)+"."+std::string(width)+"\n";
        if (!i && paired) result+="dcl_output o1.zw\n";
    }
    return result;
}

ShaderMatches match_declarations(const Interface &vs,const Interface &ps,std::span<const ShaderPredicate> rules,
                                 std::span<const TextureSample> samples,ShadowSample single,std::span<const u32> pixelCode) {
    ShaderMatches result;
    for (bool vertex:{true,false}) {
        const auto &shader=vertex?vs:ps;
        if (shader.stage!=(vertex?VK_SHADER_STAGE_VERTEX_BIT:VK_SHADER_STAGE_FRAGMENT_BIT)) continue;
        std::string evidence,normalHeader;
        std::optional<std::string> inputHeader;
        auto io=[&]() -> std::string & {
            if (!inputHeader) inputHeader=vertex?vertex_declarations(shader,true):
                pixelCode.empty()?std::string{}:shader_declarations(shader,true,pixelCode);
            return *inputHeader;
        };
        auto &filter=vertex?result.vertex:result.pixel;
        bool callbacks=false;
        for (const auto &rule:rules) {
            if (!(vertex?rule.vertex:rule.pixel)) continue;
            if (rule.normal) {
                if (!vertex) continue;
                if (normalHeader.empty()) normalHeader=vertex_declarations(shader);
                if (!normalHeader.empty() && apply_pattern(normalHeader,rule.normal->header,{}))
                    result.normalChecks.emplace_back(rule.normal->parameter,rule.normal->value);
                continue;
            }
            if (rule.fade && (vertex || result.fade || !matches_fade(shader,rule.fade->scope))) continue;
            if (rule.single && (vertex || result.single || single.role!=rule.single->role ||
                single.slot<0 || size_t(single.slot)>=shader.t.size())) continue;
            if (rule.signature && !matches(shader,*rule.signature)) continue;
            if (rule.lodCopy && !shader.lodCopy) continue;
            if (rule.factor && std::none_of(shader.scalarProducts.begin(),shader.scalarProducts.end(),
                [&](float c){return c>=rule.factor->begin && c<rule.factor->end;})) continue;
            if (!std::all_of(rule.samples.begin(),rule.samples.end(),[&](const SampleCondition &condition) {
                for (auto sample:samples) {
                    if (sample.slot>=24) continue;
                    if (!sample.channels) return false;
                    if (sample.channels<condition.firstMin || sample.channels>condition.firstMax) continue;
                    return sample.channels>=condition.channelsMin && sample.channels<=condition.channelsMax &&
                           (condition.slot<0 || int(sample.slot)==condition.slot);
                }
                return false;
            })) continue;
            if (!rule.patterns.empty()) {
                auto *header=&evidence;
                if (rule.inputs) {
                    header=&io();
                    if (header->empty()) continue;
                } else if (evidence.empty()) evidence=shader_declarations(shader);
                if (!std::all_of(rule.patterns.begin(),rule.patterns.end(),[&](const auto &pattern) {
                    return apply_pattern(*header,pattern,{});
                })) continue;
            }
            if (rule.filter && !filter) filter=rule.filter;
            if (rule.fade) result.fade=rule.fade;
            if (rule.single) {result.single=rule.single;result.shadowSlot=single.slot;}
            if (rule.compositePoint) {result.compositePoint=true;continue;}
            if (rule.commands.before || rule.commands.after) {
                callbacks=true;
                result.commands.push_back(rule.commands);
            }
        }
        if (callbacks && !filter) {
            filter=1.f;
            if (vertex) result.implicitVertexFilter=true;
        }
    }
    return result;
}
} // namespace ef
