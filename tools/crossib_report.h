#pragma once
#include "scene_inputs.h"
#include "compute/kernels.h"
#include "shader/predicates.h"
#include <cstring>
#include <iostream>

namespace ef::audit {
// Synthetic, typed vertex interfaces. Let the normal matcher and the
// script's own filters choose the route, without assigning a filter ID.
inline Interface cross_input(CrossIBVertex pass) {
    Interface vs{};
    vs.stage=VK_SHADER_STAGE_VERTEX_BIT;
    vs.position=vs.instanceIndex=true;
    auto add=[&](u32 rows,bool dynamic=false) {
        vs.cb.push_back({0,u32(vs.cb.size()),VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,rows*16,0});
        vs.cb.back().indexed=dynamic;
        vs.cb.back().used=rows*16;
    };
    vs.t.push_back({1,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,0,16});
    vs.t.front().readOnly=true;
    constexpr auto a=VK_FORMAT_R32G32_SFLOAT,b=VK_FORMAT_R32G32B32_SFLOAT,c=VK_FORMAT_R32G32B32A32_SFLOAT;
    constexpr auto bones=VK_FORMAT_R32G32B32A32_UINT,instance=VK_FORMAT_R32_UINT;
    add(82);
    if (pass==CrossIBVertex::Pose) {
        add(4091,true);add(4);add(11);
        vs.inputFormat={b,a,b,c,c,bones};
        vs.outputFormat={a,b,b,b,b,instance};
    } else {
        add(20);add(4091,true);
        if (pass==CrossIBVertex::Material) {
            add(11);
            vs.inputFormat={b,a,b,c,c,b,b,c,bones};
            vs.outputFormat={a,b,b,c,b,b,b,b,instance};
        } else {
            add(pass==CrossIBVertex::Outline?16:14);
            vs.inputFormat={b,a,b,c,a,c,c,bones};
            vs.outputFormat={a,b,b,c,b,b,instance};
        }
    }
    return vs;
}

inline int cross_report(const std::filesystem::path &mods,Kernels &kernels,const std::filesystem::path &actor) {
    if (actor.empty() || actor.has_root_path() || std::find(actor.begin(),actor.end(),"..")!=actor.end() ||
        !std::filesystem::is_directory(mods/actor)) return 2;
    SceneGroup group(mods/actor,1);
    if (group.draws.empty()) return 2;
    Scripts vm;
    // The last declared row carries a tag. The five rows outside the
    // declared CB must stay zero even if adjacent memory contains data.
    constexpr size_t length=4091*16;
    u32 copies{},badTails{},tag{};
    vm.set_dispatch([&](const auto &path,Compute &cs) {
        for (const auto &slot:cs.inputs) {
            if (!slot.data || !slot.data->bytes || slot.data->bytes->size()!=65536) continue;
            auto bytes=slot.read();
            if (bytes.size()!=65536) continue;
            u32 value{};
            std::memcpy(&value,bytes.data()+length-16,4);
            if ((value&0xffffff00u)!=0x76674300u) continue;
            ++copies;
            if (std::any_of(bytes.begin()+length,bytes.end(),[](auto c){return c!=0;})) ++badTails;
        }
        return kernels.execute(path,cs);
    });
    vm.load(mods);
    kernels.prewarm(vm.compute_files());
    kernels.finish_prewarm();
    Frame frame{};
    frame.width=3840;frame.height=2160;frame.focused=true;
    auto &source=group.regular;
    u32 failures=0,missing=0,points=0;
    using enum CrossIBVertex;
    for (const auto &[layout,name]:{std::pair{Pose,"pose"},std::pair{Prepass,"prepass"},
                                    std::pair{Material,"material"},std::pair{Outline,"outline"}}) {
        const auto vs=cross_input(layout);
        const auto selected=cross_ib_vertex(vs);
        if (selected!=layout) return 4;
        const auto regex=match_declarations(vs,{},vm.shader_predicates());
        const u32 cb=layout==Pose?1:2;
        const auto before=copies,errors=failures;
        u32 packets=0;
        tag=0x76674300u+u32(layout);
        auto storage=source.constants.write();
        std::memcpy(storage.data()+length-16,&tag,4);
        std::fill(storage.begin()+length,storage.end(),0x66);
        for (unsigned turn=0;turn<3;++turn) {
            frame.time+=1.f/60;
            vm.present(frame);
            auto input=source.make(vm,layout==Pose?31:3,1,1+turn+4*u32(layout));
            input.vertex.declared=input.vertex.bound=true;
            input.legacyVertex=selected;
            if (regex.vertex) {
                input.vertexFilter=*regex.vertex;
                input.vertex.filterSet=true;
                input.vertex.implicitFilter=regex.implicitVertexFilter;
            }
            for (u32 i=0;i<4;++i) {
                input.vsSize[i]=vs.cb[i].used/16;
                input.vsDeclaredBytes[i]=vs.cb[i].size;
                input.vertex.cbType[i]=vs.cb[i].indexed?2:1;
            }
            input.vertex.type[0]=2;input.vertex.stride[0]=16;
            input.resolve=[&,original=input.resolve](std::string_view slot)->View {
                if (!slot.starts_with("vs-cb")) return original(slot);
                if (slot!=(cb==1?"vs-cb1":"vs-cb2")) return {};
                auto v=source.constants;
                v.original=DrawSlots::source_slot(DrawSlots::VertexConstants,cb);
                v.length=length;
                return v;
            };
            for (const auto &[hash,count,first]:group.draws) {
                input.hash=hash;input.count=count;input.first=first;
                auto result=vm.execute(input);
                if (result.failed && failures<4)
                    std::cerr<<name<<" ib="<<std::hex<<hash<<std::dec<<" reason="<<result.reason<<'\n';
                failures+=result.failed;
                missing+=result.missingTexture;
                packets+=u32(result.draws.size());
                for (const auto &p:result.draws) points+=p.nonIndexed && p.draw.count==4096;
            }
        }
        std::cout<<"Pass "<<name<<" packets="<<packets<<" taggedInputs="<<copies-before
                 <<" failed="<<failures-errors<<'\n';
    }
    std::cout<<"CrossIB candidates="<<vm.stats().legacyVertexFilters<<" taggedInputs="<<copies
             <<" badTails="<<badTails<<" pointPackets="<<points<<" missing="<<missing
             <<" invalid="<<vm.stats().invalid<<" errors="<<vm.stats().errors<<'\n';
    if (badTails || points || failures || missing || vm.stats().errors || vm.stats().invalid) return 5;
    return copies?0:6;
}
} // namespace ef::audit
