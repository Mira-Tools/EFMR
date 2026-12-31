#include "predicates.h"
#include "sample_graph.h"
#include <unordered_map>

namespace ef {
namespace {
struct Decoration {
    u32 location=UINT32_MAX;
    bool position{},flat{},perspectiveFree{},centroid{},sample{},packed{};
    void add(std::span<const u32> p) {
        switch (p[2]) {
        case SpvDecorationLocation:if (p.size()==4) location=p[3];break;
        case SpvDecorationBuiltIn:position=p.size()==4 && p[3]==SpvBuiltInFragCoord;break;
        case SpvDecorationFlat:flat=true;break;
        case SpvDecorationNoPerspective:perspectiveFree=true;break;
        case SpvDecorationCentroid:centroid=true;break;
        case SpvDecorationSample:sample=true;break;
        case SpvDecorationComponent:case SpvDecorationIndex:packed=true;break;
        default:break;
        }
    }
};
struct Input {
    Decoration flags;
    u32 id{},mask{};
};
struct InputPointer {u32 slot{},laneMask{},handled{};};
struct Value {u32 origins{},width{},handled{},scalarMask{1};};
u32 width(const shader::SampleGraph &g,u32 type) {
    if (auto v=g.op(type,SpvOpTypeVector,4)) return v[3]<=4?v[3]:0;
    return g.op(type,SpvOpTypeFloat) || g.op(type,SpvOpTypeInt)?1:0;
}
u32 coordinates(const shader::SampleGraph &g,u32 id) {
    const auto pair=g.op(id,SpvOpSampledImage,5);
    const auto type=pair?g.op(pair[1],SpvOpTypeSampledImage,3):nullptr;
    const auto image=type?g.op(type[2],SpvOpTypeImage):nullptr;
    if (!image || (image[0]>>16)<9) return 0;
    switch (image[3]) {
    case SpvDim1D:return 1+image[5];
    case SpvDim2D:return 2+image[5];
    case SpvDimCube:case SpvDim3D:return 3+image[5];
    default:return 0;
    }
}
}

// Run only for declaration filters that inspect pixel inputs. DXBC can
// declare just xy even when the SPIR-V input variable has four lanes.
std::optional<std::string> pixel_inputs(const Interface &stage,std::span<const u32> words) {
    if (stage.stage!=VK_SHADER_STAGE_FRAGMENT_BIT || stage.complexIO) return {};
    shader::SampleGraph g;
    std::unordered_map<u32,Decoration> decorations;
    std::unordered_map<u32,InputPointer> pointers;
    std::unordered_map<u32,Value> values;
    std::array<Input,17> inputs{};
    bool valid=true;
    const auto read=[&](u32 origins,u32 mask) {
        while (origins) {
            inputs[std::countr_zero(origins)].mask|=mask;
            origins&=origins-1;
        }
    };
    const auto parsed=g.parse(words,[&](const spv_parsed_instruction_t &ins) {
        if (!valid) return;
        const auto p=ins.words;
        const auto n=ins.num_words,op=ins.opcode;
        if (op==SpvOpDecorate && n>=3) {
            decorations[p[1]].add({p,n});return;
        }
        if (op==SpvOpGroupDecorate || op==SpvOpGroupMemberDecorate) {valid=false;return;}
        if (op==SpvOpVariable && n>=4 && p[3]==SpvStorageClassInput) {
            const auto d=decorations[p[2]];
            if ((!d.position && d.location>=stage.inputFormat.size()) || d.packed || (d.centroid && d.sample) ||
                (d.flat && (d.perspectiveFree || d.centroid || d.sample))) {valid=false;return;}
            const auto slot=d.position?0:d.location+1;
            if (inputs[slot].id) {valid=false;return;}
            inputs[slot]={d,p[2]};
            pointers.emplace(p[2],InputPointer{slot});
            return;
        }
        if (!g.functions) return;
        // A scalar input load can select a vector lane through a pointer instead
        // of extracting it from a full vector. Only a constant index proves the lane.
        if ((op==SpvOpAccessChain || op==SpvOpInBoundsAccessChain) && n==5) {
            auto base=pointers.find(p[3]);
            if (base==pointers.end()) return;
            auto var=g.op(p[3],SpvOpVariable);
            auto ptr=var?g.op(var[1],SpvOpTypePointer,4):nullptr;
            auto vec=ptr?g.op(ptr[3],SpvOpTypeVector,4):nullptr;
            auto index=g.op(p[4],SpvOpConstant,4);
            if (!vec || vec[3]>4 || !index || index[3]>=vec[3]) {valid=false;return;}
            ++base->second.handled;
            pointers.emplace(p[2],InputPointer{base->second.slot,1u<<index[3]});
            return;
        }
        if (op==SpvOpLoad && n>=4) {
            auto ptr=pointers.find(p[3]);
            if (ptr==pointers.end()) return;
            auto &[slot,mask,handled]=ptr->second;
            const auto w=width(g,p[1]);
            if (!w || (mask && w!=1)) {valid=false;return;}
            ++handled;
            values.emplace(p[2],Value{1u<<slot,w,0,mask?mask:1});
            return;
        }
        u32 forward=0;
        for (const auto &operand:std::span(ins.operands,ins.num_operands)) {
            if (operand.type!=SPV_OPERAND_TYPE_ID) continue;
            const auto at=operand.offset;
            auto source=values.find(p[at]);
            if (source==values.end()) continue;
            auto &v=source->second;
            ++v.handled;
            if (v.width==1) read(v.origins,v.scalarMask);
            else if (op==SpvOpCompositeExtract && at==3 && n==5 && p[4]<v.width)
                read(v.origins,1u<<p[4]);
            else if (op==SpvOpVectorShuffle && n>=7 && (at==3 || at==4)) {
                if (p[3]>=g.ids.size() || !g.ids[p[3]].word) {valid=false;return;}
                const auto left=width(g,g.words[g.ids[p[3]].word+1]);
                if (!left) {valid=false;return;}
                for (u32 k=5;k<n;++k) {
                    if (p[k]==UINT32_MAX || (p[k]<left)!=(at==3)) continue;
                    const auto lane=p[k]-(at==3?0u:left);
                    if (lane>=v.width) {valid=false;return;}
                    read(v.origins,1u<<lane);
                }
            } else if ((op==SpvOpImageSampleImplicitLod || op==SpvOpImageSampleExplicitLod) &&
                       at==4 && coordinates(g,p[3])==v.width) read(v.origins,(1u<<v.width)-1);
            else if (op==SpvOpStore && at==2) {
                const auto dst=g.op(p[1],SpvOpVariable);
                if (!dst || dst[3]!=SpvStorageClassOutput) {valid=false;return;}
                read(v.origins,(1u<<v.width)-1);
            } else if ((op==SpvOpFAdd || op==SpvOpFMul || op==SpvOpFSub || op==SpvOpCopyObject ||
                        op==SpvOpConvertFToS || op==SpvOpConvertFToU || op==SpvOpConvertSToF ||
                        op==SpvOpConvertUToF) && width(g,p[1])==v.width) forward|=v.origins;
            else {valid=false;return;}
        }
        if (forward) values.emplace(p[2],Value{forward,width(g,p[1])});
    });
    if (!parsed || !valid) return {};
    for (const auto &[id,ptr]:pointers)
        if (!ptr.handled || ptr.handled!=g.ids[id].uses) return {};
    for (auto &[id,value]:values)
        if (g.ids[id].uses!=value.handled) return {};
    std::string result;
    for (u32 i=0;i<inputs.size();++i) {
        const auto &[d,id,mask]=inputs[i];
        if (!id) continue;
        if (!mask) return {};
        if (!i) result+="dcl_input_ps_siv linear noperspective";
        else {
            result+=d.flat?"dcl_input_ps constant":"dcl_input_ps linear";
            if (d.perspectiveFree) result+=" noperspective";
            if (d.centroid) result+=" centroid";
            if (d.sample) result+=" sample";
        }
        result+=" v"+std::to_string(i)+".";
        for (u32 lane=0;lane<4;++lane) if (mask&(1u<<lane)) result+="xyzw"[lane];
        result+=i?"\n":", position\n";
    }
    return result;
}
} // namespace ef
