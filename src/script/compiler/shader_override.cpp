#include "compiler.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>

namespace ef::script {
// The original hashes identify *declarations requested by the script*.
// They are never compared with a Vulkan module hash. Only a pure filter
// with a known meaning in this directory is eligible for projection.
static CrossIBVertex legacy_interface(uint64_t hash) {
    using enum CrossIBVertex;
    switch(hash) {
    case 0xf11c7e1dbf876a69ull:
    case 0xbbc56f5c4a535c8eull:return Pose;
    case 0x303f45d5266d0369ull:return Prepass;
    case 0x7b3a141f99cd9b39ull:return CompactPrepass;
    case 0x1479b2b594b9c91aull:return Material;
    case 0xc6e55aaa8f4b3218ull:return WideMaterial;
    case 0x784f11ae11c97112ull:return Outline;
    case 0xd657fd46ea491719ull:return PairedPose;
    case 0x42dd9f741023c301ull:return PairedPrepass;
    case 0x782ce44386acac15ull:return PairedMaterial;
    case 0x89128ef0a1fae997ull:return TexturedPrepass;
    case 0x5917c7d5faf324eeull:return PairedWideMaterial;
    case 0x8303d433a3418033ull:return PairedOutline;
    default:return None;
    }
}

Id Compiler::vertex_scope(const fs::path &dir) {
    auto [it,added]=vertexScopes.try_emplace(dir,Id(program.vertexFilters.size()));
    if (added) program.vertexFilters.emplace_back();
    return it->second;
}

void Compiler::local_vertex_reads(const fs::path &dir,size_t first) {
    // Command lists can be called from another file. Bind the read to
    // its declaring directory, including later sibling filter libraries.
    for (size_t i=first;i<program.exprs.size();++i) {
        auto &e=program.exprs[i];
        if (e.op==Code::Value && program.symbols[e.a].name=="vs") {
            e.op=Code::LegacyVertex;
            e.b=vertex_scope(dir);
        }
    }
}

void Compiler::load_shader_override(const Section &s,Id key,const fs::path &dir) {
    uint64_t hash{},vulkan{};
    std::optional<float> filter;
    unsigned share=0;
    bool scaled=false;
    auto reject=[&](const char *why) {
        ++program.stats.invalid;
        ++program.failures[string("shader override ")+why];
    };
    for (const auto &line:s.lines) {
        auto [name,raw]=pair_of(line);
        auto v=lower(raw);
        if (name=="hash" || (!native && name=="hash_vulkan")) {
            auto &destination=name=="hash"?hash:vulkan;
            take(v,"0x");
            if (destination || v.size()!=16) return reject("hash");
            auto parsed=std::from_chars(v.data(),v.data()+v.size(),destination,16);
            if (parsed.ec!=std::errc{} || parsed.ptr!=v.data()+v.size() || !destination) return reject("hash");
        } else if (name=="filter_index") {
            char *end{};
            auto value=std::strtof(v.c_str(),&end);
            if (end==v.c_str() || *end || !std::isfinite(value)) return reject("filter");
            filter=value;
        } else if (name=="allow_duplicate_hash") {
            if (v=="overrule") share=2;
            else if (v=="true" || v=="1") share=1;
            else if (v!="false" && v!="0") return reject("duplicate option");
        } else if (name=="only_when") {
            // The runtime skips the section before building the draw input.
            if (!native || v!="follow_scale") return reject("unsupported condition");
            scaled=program.stats.features.followScale=true;
        } else if (name=="depth_filter" || name=="model" || name=="disable_scissor" ||
                   name=="condition" || name.starts_with("match_")) {
            // An ignored condition could turn a scoped skip into a global one.
            return reject("unsupported condition");
        }
    }
    if (vulkan) hash=vulkan;
    if (!hash) return reject("missing hash");
    const auto before=program.stats.invalid;
    compile(key,s,dir);
    program.lists.at(key).scaledOnly=scaled;
    const auto post=program.intern("#shaderpost"+std::to_string(program.stats.sections));
    compile(post,s,dir,true);
    auto &after=program.lists.at(post);
    if (std::any_of(after.code.begin(),after.code.end(),[](const auto &op){
        return op.op!=Op::Branch && op.op!=Op::Jump;
    })) program.lists.at(key).post=post;
    if (program.stats.invalid!=before) return;
    if (!expandedDraw && !vulkan && filter && program.lists.at(key).code.empty() && !program.lists.at(key).post) {
        const auto layout=legacy_interface(hash);
        if (layout!=CrossIBVertex::None) {
            // If the projection loses a distinction between two requested
            // indices, do not choose either of them.
            auto value=(*filter>=200 && *filter<=204 && std::trunc(*filter)==*filter)?unsigned(*filter):1u;
            program.vertexFilters[vertex_scope(dir)].add(layout,std::uint8_t(value));
            ++program.stats.legacyVertexFilters;
        }
    }
    auto &group=program.shaderOverrides[hash];
    if (group.ids.empty()) group.share=share;
    else if (share==2 || group.share==2) group.share=2;
    else if (!share || !group.share) {
        ++program.stats.shaderConflicts;
        group.share=0;
    }
    if (filter) group.filter=*filter;
    group.ids.push_back(key);
    ++program.stats.shaderOverrides;
}
}
