#include "variant_prediction.h"
#include "variant_warmup.h"
#include "pipeline_recipe.h"
#include "variant_build.h"
#include "variant_profile.h"
#include "efmi/rules.h"
#include "compute/module_cache.h"
#include "vulkan/runtime_state.h"
#include <algorithm>
#include <chrono>

namespace ef::vk {
using Mode=FragmentMode;

bool VariantRequest::depth(const GraphicsPipeline &g) const {
    return (mode==Mode::Cutout || mode==Mode::TranslucentShadow) && !g.ps.outputs && !g.ps.inputFormat[0];
}

bool VariantRequest::supported(const GraphicsPipeline &g) const {
    if (wide && g.blendOffset==UINT32_MAX) return false;
    if (noFade && (!g.pixelSource || g.pixelSource->fadeOperand==0 ||
        (g.ps.outputs!=3 && g.ps.outputs!=31 && !g.ps.cameraFade))) return false;
    if (!effect()) return !rain && (wide || noFade);
    if (!g.layout->extended) return false;
    if (depth(g)) {
        if (rain || noFade || !g.fixed) return false;
        return g.vs.outputFormat[0]==VK_FORMAT_R32G32_SFLOAT ||
               (!g.vs.outputFormat[0] && g.vs.inputFormat[1]==VK_FORMAT_R32G32_SFLOAT);
    }
    if (!g.pixelSource) return false;
    if (mode==Mode::Script)
        return !rain && g.script.enabled[0] && (!noFade || g.ps.cameraFade) && !rt->scripts.shader_rules().empty();
    if (mode==Mode::TranslucentShadow) return !rain && !noFade && g.ps.uv0;
    if (!g.pixelSource->effects) return false;
    if (mode==Mode::Glow) return g.glow.enabled[rain];
    if (mode==Mode::Rain) return rain && g.rain.enabled[1];
    if (mode==Mode::Cutout || mode==Mode::MaskedGlow)
        return (g.ps.outputs || g.ps.inputFormat[0]) && !g.recipe->depthFragment &&
               g.masked.mode==mode && g.masked.enabled[rain];
    return false;
}

const char *VariantRequest::name() const {
    switch (mode) {
        case Mode::Glow:return "glow";
        case Mode::Rain:return "rain";
        case Mode::Cutout:return "cutout";
        case Mode::MaskedGlow:return "maskedGlow";
        case Mode::Script:return "script";
        case Mode::TranslucentShadow:return "shadow";
        default:return "base";
    }
}

namespace {
using Clock=std::chrono::steady_clock;
constexpr VariantRequest wideBase{Mode::NoFade,true},wideGlow{Mode::Glow,true};

VariantFamily family(const GraphicsPipeline &g) {
    const auto &info=g.recipe->snapshot.info;
    auto pass=u32(g.depthWrite) | (g.stencil<<1) | (g.depthTest<<2) |
        ((g.pixelSource && g.pixelSource->visibilityEdit)<<3) | (info.subpass<<6);
    // Full-size, clipped and dynamic passes can share both shader modules
    // yet only one of them may actually receive a material replacement.
    if (auto vp=info.pViewportState) {
        if (vp->pViewports && vp->viewportCount) pass|=vp->pViewports->height<0?16u:32u;
        if (vp->pScissors && vp->scissorCount) pass^=crc32c(vp->pScissors,sizeof(VkRect2D));
    }
    return {g.vs.moduleHash,g.ps.moduleHash,g.stride[2],g.ps.outputs,g.layout->extras,pass};
}

bool replayable(const GraphicsPipeline &g) {
    return g.recipe && g.layout && g.perVertex[0] && g.perVertex[2] &&
           !g.recipe->snapshot.info.flags && rt->graphicsCache.handle;
}
} // namespace

struct WarmExtras {
    std::vector<std::pair<unsigned,std::shared_ptr<WarmVariant>>> jobs;
    uint64_t throttled{},queueFull{},learned{};
};

void forget_warmed_scripts(GraphicsPipeline &g) {
    if (!g.warmExtras) return;
    auto &extras=*g.warmExtras;
    constexpr unsigned first=unsigned(Mode::Script)<<3;
    std::erase_if(extras.jobs,[](const auto &entry){return (entry.first>>3)==unsigned(Mode::Script);});
    constexpr uint64_t keep=~(0xffull<<first);
    extras.learned&=keep;
    extras.throttled&=keep;
    extras.queueFull&=keep;
}

void prewarm_variants(GraphicsPipeline &g,bool speculate) noexcept {
    if (!replayable(g)) return;
    try {
        auto extras=[&]() -> WarmExtras & {
            if (!g.warmExtras) g.warmExtras=std::make_shared<WarmExtras>();
            return *g.warmExtras;
        };
        auto schedule=[&](VariantRequest r,unsigned priority) {
            const auto slot=r.slot();
            std::shared_ptr<WarmVariant> out;
            const auto result=schedule_warm(g,r,priority,out);
            if (g.warmExtras) {
                g.warmExtras->throttled&=~(1ull<<slot);
                g.warmExtras->queueFull&=~(1ull<<slot);
            }
            if (result==WarmAdmission::Throttled) extras().throttled|=1ull<<slot;
            if (result==WarmAdmission::Full) extras().queueFull|=1ull<<slot;
            if (result==WarmAdmission::Accepted) {
                if (slot==wideBase.slot()) g.warmWide=std::move(out);
                else if (slot==wideGlow.slot()) g.warmGlow=std::move(out);
                else extras().jobs.emplace_back(slot,std::move(out));
            }
            return result==WarmAdmission::Accepted;
        };
        if (auto *p=rt->graphicsCache.profile.get();p && g.vs.moduleHash && !p->history.empty()) {
            auto found=p->history.find(family(g));
            if (found!=p->history.end()) {
                auto costs=found->second;
                for (;;) {
                    auto top=std::max_element(costs.begin(),costs.end());
                    const auto slot=unsigned(top-costs.begin());
                    const auto cost=std::exchange(*top,0);
                    if (!cost) break;
                    VariantRequest r{Mode(slot>>3),bool(slot&1),bool(slot&2),bool(slot&4)};
                    if (!r.supported(g)) continue;
                    extras().learned|=1ull<<slot;
                    if (schedule(r,1u+cost)) ++p->window.learned;
                }
                if (g.warmExtras && g.warmExtras->learned) return;
            }
        }
        // Cold guesses remain restricted to the rolling skinned passes.
        if (!speculate || g.blendOffset==UINT32_MAX || (g.stride[2]!=12 && g.stride[2]!=4) ||
            g.vs.t.empty() || g.vs.t[0].stride!=16 || g.vs.t[0].type!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER ||
            (g.ps.outputs!=0 && g.ps.outputs!=3 && g.ps.outputs!=31)) return;
        if (g.glow.enabled[0]) schedule(wideGlow,1);
        schedule(wideBase,0);
    } catch (...) { /* The original synchronous path remains available. */ }
}

namespace {
void observe(VariantProfile &profile,const GraphicsPipeline &g,const char *mode,const char *reason,
             bool wide,bool rain,bool noFade,bool cached,uint64_t foreground,uint64_t driver) {
    auto &w=profile.window;
    if (driver) {
        ++w.sync;
        w.syncNs+=driver;
    }
    if (foreground<2000000 || foreground<=w.slow.back().ns) return;
    VariantProfile::Slow sample{foreground,rt->frame,g.vs.fingerprint,g.ps.fingerprint,
                                mode,reason,wide,rain,noFade,cached};
    for (auto &row:w.slow) if (sample.ns>row.ns) std::swap(sample,row);
}

void remember(VariantProfile &profile,const GraphicsPipeline &g,VariantRequest request,uint64_t ns) noexcept {
    if (!g.vs.moduleHash || !replayable(g) || !request.supported(g)) return;
    try {
        auto key=family(g);
        auto &map=profile.history;
        if (map.size()>=VariantProfile::capacity && !map.contains(key)) map.erase(map.begin());
        auto &score=map[key][request.slot()];
        auto cost=std::clamp<uint64_t>((ns+999999)/1000000,1,255);
        if (cost>score) {score=uint8_t(cost);profile.dirty=true;}
    } catch (...) { /* A failed hint allocation cannot invalidate a draw. */ }
}
} // namespace

VkPipeline demand_variant(GraphicsPipeline &g,bool wide,const GraphicsPipeline::Variant *effect,bool rain,bool noFade) {
    const VariantRequest request{effect?effect->mode:Mode::NoFade,wide,rain,noFade};
    const auto slot=request.slot();
    const auto started=Clock::now();
    auto &m=rt->metrics;
    const auto before=m.variantCost.ns;
    WarmClaim claim;
    VkPipeline result{};
    const bool derived=(effect==&g.masked || effect==&g.shadow) && g.recipe->depthFragment;
    const auto extras=g.warmExtras.get();
    if (derived) claim.reason="depth";
    else if (effect==&g.script || effect==&g.shadow) claim.reason="dynamic";
    if (extras && (extras->throttled&(1ull<<slot))) claim.reason="throttled";
    else if (extras && (extras->queueFull&(1ull<<slot))) claim.reason="queueFull";
    else if (slot==wideBase.slot()) result=claim_warm(g.warmWide,claim,&g);
    else if (slot==wideGlow.slot()) result=claim_warm(g.warmGlow,claim,&g);
    else if (extras) for (auto &[index,job]:extras->jobs) if (index==slot) {
        result=claim_warm(job,claim,&g);
        break;
    }
    const bool warmed=result!=nullptr;
    if (!result) result=build_variant(g,g.recipe->snapshot.info,nullptr,wide,effect,rain,noFade);
    if (auto *profile=rt->graphicsCache.profile.get()) {
        const auto ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-started).count());
        if (extras && (extras->learned&(1ull<<slot))) {
            if (!warmed) ++profile->window.learnedMisses;
            else if (claim.waited) ++profile->window.waited;
            else ++profile->window.ready;
        }
        const bool cached=rt->graphicsCache.select(nullptr,{&g.recipe->snapshot.info,1})!=nullptr;
        observe(*profile,g,request.name(),claim.reason,wide,rain,noFade,cached,ns,m.variantCost.ns-before);
        if (result) remember(*profile,g,request,warmed?claim.cost:ns);
    }
    return result;
}

void report_other_variant(const GraphicsPipeline &g,bool wide,bool rain,bool noFade,
                          const char *mode,uint64_t ns,bool cached) {
    if (auto *profile=rt->graphicsCache.profile.get())
        observe(*profile,g,mode,"direct",wide,rain,noFade,cached,ns,ns);
}

void GraphicsCache::report(std::ostream &log) {
    if (!profile) return;
    VariantProfile::Background b;
    {
        std::lock_guard lock(profile->backgroundLock);
        b=std::exchange(profile->background,{});
    }
    auto &w=profile->window;
    const auto hits=programs?programs->take_hits():0;
    const auto compiled=programs?programs->take_compiled():0;
    if (hits || compiled || b.built || b.failed || w.learned || w.ready || w.waited || w.learnedMisses || w.sync || w.slow[0].ns)
        log<<"variant demand learned="<<w.learned<<" learnedReady="<<w.ready<<" learnedWait="<<w.waited
           <<" learnedMiss="<<w.learnedMisses<<" sync="<<w.sync<<" syncMs="<<w.syncNs/1e6
           <<" background="<<b.built<<" backgroundFailed="<<b.failed<<" backgroundMs="<<b.ns/1e6
           <<" backgroundMaxMs="<<b.longest/1e6<<" graphicsSpvHits="<<hits<<" graphicsCompiled="<<compiled
           <<" families="<<profile->history.size()<<'\n';
    for (const auto &row:w.slow) if (row.ns)
        log<<"variant slow frame="<<row.frame<<" ms="<<row.ns/1e6<<" mode="<<row.mode<<" path="<<row.reason
           <<" wide="<<row.wide<<" rain="<<row.rain<<" noFade="<<row.noFade<<" privateCache="<<row.cached
           <<" vs="<<std::hex<<row.vs<<" ps="<<row.ps<<std::dec<<'\n';
    w={};
}
} // namespace ef::vk
