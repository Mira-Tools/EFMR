#include "variant_warmup.h"
#include "pipeline_recipe.h"
#include "variant_build.h"
#include "variant_profile.h"
#include "efmi/rules.h"
#include "vulkan/runtime_state.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>

namespace ef::vk {
namespace {
using Clock=std::chrono::steady_clock;
using Mode=FragmentMode;
struct Request {
    // NoFade denotes the original layout. The flag independently selects
    // visibility editing, including on top of a material effect.
    Mode mode;
    bool wide,rain,noFade;
    bool effect() const {return mode!=Mode::NoFade;}
    unsigned slot() const {return (unsigned(mode)<<3) | (noFade<<2) | (rain<<1) | unsigned(wide);}
    bool supported(const GraphicsPipeline &g) const {
        if (wide && g.blendOffset==UINT32_MAX) return false;
        if (noFade && (!g.pixelSource || g.pixelSource->fadeOperand==0 ||
            (g.ps.outputs!=3 && g.ps.outputs!=31 && !g.ps.cameraFade))) return false;
        if (!effect()) return !rain && (wide || noFade);
        if (!g.pixelSource || !g.pixelSource->effects || !g.layout->extended) return false;
        if (mode==Mode::Glow) return g.glow.enabled[rain];
        if (mode==Mode::Rain) return rain && g.rain.enabled[1];
        if (mode==Mode::Cutout || mode==Mode::MaskedGlow)
            return (g.ps.outputs || g.ps.inputFormat[0]) && !g.recipe->depthFragment &&
                   g.masked.mode==mode && g.masked.enabled[rain];
        // Script rules, custom graphics and synthesized depth shaders depend
        // on live draw state. Never infer them from an earlier run.
        return false;
    }
    const char *name() const {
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
};
constexpr Request wideBase{Mode::NoFade,true},wideGlow{Mode::Glow,true};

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

// A job belongs to exactly one game pipeline. Never share a pipeline by a
// shader hash: layout, render pass, specializations and raster state matter.
struct WarmVariant {
    enum State {Queued,Building,Complete,Cancelled,Evicted};
    std::atomic<State> state{Queued};
    std::shared_ptr<const PipelineRecipe> recipe;
    std::shared_ptr<const PipelineLayout> layout;
    VkDevice device{};
    VkPipelineCache cache{};
    VkPipeline pipeline{};
    u32 stride{},queuedFrame{};
    std::chrono::steady_clock::duration cost{};
    Request request{};
    unsigned priority{};

    ~WarmVariant() { if (pipeline) api.DestroyPipeline(device,pipeline,nullptr); }

    // Only read immutable snapshot fields. Do not borrow the game's handles,
    // the VM, or a shader's mutable replica/variant map across a reload.
    void compile() {
        auto info=recipe->snapshot.info;
        info.layout=request.effect()?layout->extended:layout->layout;
        WideVertexInput input;
        if (request.wide) input.apply(info,stride);
        struct Modules {
            VkDevice device;
            std::array<VkPipelineShaderStageCreateInfo,2> stages{};
            ~Modules() {
                for (const auto &s:stages) if (s.module) api.DestroyShaderModule(device,s.module,nullptr);
            }
        } local{device};
        for (u32 i=0;i<info.stageCount;++i) {
            auto &stage=local.stages[i];
            stage=info.pStages[i];
            // Only destroy modules created by this worker, including on a failed patch.
            stage.module=nullptr;
            const auto &source=*recipe->sources[i];
            std::span<const u32> words=source.original;
            Patched patch;
            if ((request.effect() || request.noFade) && stage.stage==VK_SHADER_STAGE_FRAGMENT_BIT) {
                std::string error;
                std::optional<u32> fade;
                patch=native_fragment(source,request.effect()?layout->extras:0,
                                      request.mode,request.rain,request.noFade,fade,error);
                if (patch.words.empty()) return;
                words=patch.words;
            }
            VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            ci.pCode=words.data();
            ci.codeSize=words.size_bytes();
            VkShaderModule module{};
            if (api.CreateShaderModule(device,&ci,nullptr,&module)!=VK_SUCCESS || !module) return;
            stage.module=module;
        }
        info.pStages=local.stages.data();
        VkPipeline result{};
        if (api.CreateGraphicsPipelines(device,cache,1,&info,nullptr,&result)==VK_SUCCESS) pipeline=result;
    }
};

struct VariantWarmer {
    static constexpr size_t queueLimit=48,capacity=96;
    struct Work {
        std::weak_ptr<WarmVariant> job;
        unsigned priority{};
        VkPipeline retire{};
    };
    VkDevice device=rt->device;
    std::shared_ptr<VariantProfile> profile=rt->graphicsCache.profile;
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Work> queue;
    std::vector<std::weak_ptr<WarmVariant>> unclaimed;
    bool stop{};
    void run() {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        for (;;) {
            std::shared_ptr<WarmVariant> job;
            VkPipeline retire{};
            {
                std::unique_lock lock(mutex);
                wake.wait(lock,[&]{return stop || !queue.empty();});
                if (queue.empty()) return;
                if (!stop) job=queue.front().job.lock();
                retire=queue.front().retire;
                queue.pop_front();
            }
            // Drain retirements even on shutdown, owner destruction or
            // foreground takeover. Release before building the replacement.
            if (retire) api.DestroyPipeline(device,retire,nullptr);
            auto pending=WarmVariant::Queued;
            if (!job || !job->state.compare_exchange_strong(pending,WarmVariant::Building)) continue;
            const auto start=std::chrono::steady_clock::now();
            try {job->compile();} catch (...) { /* Let the draw retry. */ }
            job->cost=std::chrono::steady_clock::now()-start;
            if (profile) {
                const auto ns=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(job->cost).count());
                std::lock_guard lock(profile->backgroundLock);
                auto &b=profile->background;
                if (job->pipeline) ++b.built;
                else ++b.failed;
                b.ns+=ns;
                b.longest=std::max(b.longest,ns);
            }
            job->state.store(WarmVariant::Complete);
            job->state.notify_one();
        }
    }
    std::jthread worker{[this]{run();}},helper;
    ~VariantWarmer() {
        {
            std::lock_guard lock(mutex);
            stop=true;
        }
        wake.notify_all();
        // Both workers join before the queue and its mutex are released.
    }

    // Prefer a cache hit that was cheap to build over a cold compile. A
    // second worker can finish later entries while the oldest is still busy.
    auto victim(unsigned priority) {
        auto best=unclaimed.end();
        unsigned weakest=UINT32_MAX;
        for (auto it=unclaimed.begin();it!=unclaimed.end();++it) {
            auto job=it->lock();
            if (!job) return it;
            if (job->state.load()!=WarmVariant::Complete) continue;
            if (!job->pipeline) return it;
            const auto age=rt->frame-job->queuedFrame;
            const bool expensive=job->cost>=std::chrono::milliseconds(8);
            // Do not let a set of historical predictions which never get
            // drawn in this session lock out new scenes indefinitely.
            if (age<1200 && job->priority>=priority && (expensive || age<300 || job->priority>priority)) continue;
            const auto rank=2*job->priority+unsigned(expensive);
            if (rank>=weakest) continue;
            weakest=rank;
            best=it;
            if (!rank) break;
        }
        return best;
    }

    enum Result {Accepted,Full,Throttled};
    Result schedule(const GraphicsPipeline &g,Request request,unsigned priority,std::shared_ptr<WarmVariant> &out) {
        std::lock_guard lock(mutex);
        std::shared_ptr<WarmVariant> dropped;
        size_t replace=capacity;
        if (queue.size()>=queueLimit)
            std::erase_if(queue,[](const auto &work){return !work.retire && work.job.expired();});
        if (queue.size()>=queueLimit) {
            if (priority>queue.back().priority && (dropped=queue.back().job.lock())) {
                const auto slot=std::find_if(unclaimed.begin(),unclaimed.end(),[&](const auto &w){return w.lock()==dropped;});
                if (slot!=unclaimed.end()) replace=size_t(slot-unclaimed.begin());
            }
            if (replace==capacity) {++rt->metrics.warmQueueFull;return Full;}
        }
        std::shared_ptr<WarmVariant> retire;
        if (!dropped && unclaimed.size()>=capacity) {
            std::erase_if(unclaimed,[](const auto &job){return job.expired();});
            if (unclaimed.size()>=capacity) {
                auto slot=victim(priority);
                if (slot==unclaimed.end()) {++rt->metrics.warmThrottled;return Throttled;}
                retire=slot->lock();
                replace=size_t(slot-unclaimed.begin());
            }
        }
        auto job=std::make_shared<WarmVariant>();
        job->recipe=g.recipe;
        job->layout=g.layout;
        job->device=rt->device;
        job->cache=rt->graphicsCache.handle;
        job->stride=g.stride[2];
        job->request=request;
        job->priority=priority;
        job->queuedFrame=rt->frame;
        const auto pos=std::find_if(queue.begin(),queue.end(),[&](const Work &w){return w.priority<priority;});
        auto &work=*queue.insert(pos,Work{job,priority});
        if (dropped) {
            // The mutex excludes worker acquisition. Preserve any outstanding
            // retirement owned by the displaced entry.
            dropped->state.store(WarmVariant::Evicted);
            work.retire=queue.back().retire;
            queue.pop_back();
            ++rt->metrics.warmEvicted;
        }
        if (retire) {
            // Both schedule and take_warmed run under the registry guard.
            // Complete publishes the worker's final write to the handle.
            if ((work.retire=std::exchange(retire->pipeline,nullptr))) {
                retire->state.store(WarmVariant::Evicted);
                ++rt->metrics.warmEvicted;
            }
        }
        if (replace<capacity) unclaimed[replace]=job;
        else unclaimed.emplace_back(job);
        out=std::move(job);
        ++rt->metrics.warmQueued;
        wake.notify_one();
        // Pay for a second compiler only on a burst. It reads the same
        // immutable recipes and never needs the recording thread's guard.
        if (queue.size()>=4 && !helper.joinable()) helper=std::jthread([this]{run();});
        return Accepted;
    }
};

void prewarm_variants(GraphicsPipeline &g,bool speculate) noexcept {
    if (!replayable(g)) return;
    try {
        auto extras=[&]() -> WarmExtras & {
            if (!g.warmExtras) g.warmExtras=std::make_shared<WarmExtras>();
            return *g.warmExtras;
        };
        auto schedule=[&](Request r,unsigned priority) {
            auto &warmer=rt->variantWarmer;
            if (!warmer) warmer=std::make_shared<VariantWarmer>();
            const auto slot=r.slot();
            std::shared_ptr<WarmVariant> out;
            const auto result=warmer->schedule(g,r,priority,out);
            if (g.warmExtras) {
                g.warmExtras->throttled&=~(1ull<<slot);
                g.warmExtras->queueFull&=~(1ull<<slot);
            }
            if (result==VariantWarmer::Throttled) extras().throttled|=1ull<<slot;
            if (result==VariantWarmer::Full) extras().queueFull|=1ull<<slot;
            if (result==VariantWarmer::Accepted) {
                if (slot==wideBase.slot()) g.warmWide=std::move(out);
                else if (slot==wideGlow.slot()) g.warmGlow=std::move(out);
                else extras().jobs.emplace_back(slot,std::move(out));
            }
            return result==VariantWarmer::Accepted;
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
                    Request r{Mode(slot>>3),bool(slot&1),bool(slot&2),bool(slot&4)};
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
struct Claim {
    const char *reason="unseen";
    uint64_t cost{};
    bool waited{};
};
VkPipeline consume(std::shared_ptr<WarmVariant> &pending,Claim &claim) {
    if (!pending) return {};
    auto job=std::move(pending);
    auto expected=WarmVariant::Queued;
    if (job->state.compare_exchange_strong(expected,WarmVariant::Cancelled)) {
        // Never wait for another pipeline ahead of us in the queue.
        ++rt->metrics.warmMisses;
        claim.reason="takeover";
        return {};
    }
    auto &m=rt->metrics;
    if (expected==WarmVariant::Evicted) {++m.warmLate;claim.reason="evicted";return {};}
    if (expected==WarmVariant::Building) {
        claim.waited=true;
        ++m.warmWaits;
        Timing::Measure wait{m.warmWait};
        job->state.wait(WarmVariant::Building);
    }
    if (!job->pipeline) {++m.warmFailed;claim.reason="failed";return {};}
    claim.cost=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(job->cost).count());
    claim.reason=claim.waited?"waiting":"ready";
    if (expected==WarmVariant::Complete) ++m.warmHits;
    ++m.builtVariants;
    rt->graphicsCache.recorded(job->cache);
    return std::exchange(job->pipeline,nullptr);
}
} // namespace

VkPipeline take_warmed(std::shared_ptr<WarmVariant> &pending) {
    Claim claim;
    return consume(pending,claim);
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

void remember(VariantProfile &profile,const GraphicsPipeline &g,Request request,uint64_t ns) noexcept {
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
    const Request request{effect?effect->mode:Mode::NoFade,wide,rain,noFade};
    const auto slot=request.slot();
    const auto started=Clock::now();
    auto &m=rt->metrics;
    const auto before=m.variantCost.ns;
    Claim claim;
    VkPipeline result{};
    const bool derived=(effect==&g.masked || effect==&g.shadow) && g.recipe->depthFragment;
    const auto extras=g.warmExtras.get();
    if (derived) claim.reason="depth";
    else if (effect==&g.script || effect==&g.shadow) claim.reason="dynamic";
    else if (extras && (extras->throttled&(1ull<<slot))) claim.reason="throttled";
    else if (extras && (extras->queueFull&(1ull<<slot))) claim.reason="queueFull";
    else if (slot==wideBase.slot()) result=consume(g.warmWide,claim);
    else if (slot==wideGlow.slot()) result=consume(g.warmGlow,claim);
    else if (extras) for (auto &[index,job]:extras->jobs) if (index==slot) {
        result=consume(job,claim);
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
        if (result && !derived) remember(*profile,g,request,warmed?claim.cost:ns);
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
    if (b.built || b.failed || w.learned || w.ready || w.waited || w.learnedMisses || w.sync || w.slow[0].ns)
        log<<"variant demand learned="<<w.learned<<" learnedReady="<<w.ready<<" learnedWait="<<w.waited
           <<" learnedMiss="<<w.learnedMisses<<" sync="<<w.sync<<" syncMs="<<w.syncNs/1e6
           <<" background="<<b.built<<" backgroundFailed="<<b.failed<<" backgroundMs="<<b.ns/1e6
           <<" backgroundMaxMs="<<b.longest/1e6
           <<" families="<<profile->history.size()<<'\n';
    for (const auto &row:w.slow) if (row.ns)
        log<<"variant slow frame="<<row.frame<<" ms="<<row.ns/1e6<<" mode="<<row.mode<<" path="<<row.reason
           <<" wide="<<row.wide<<" rain="<<row.rain<<" noFade="<<row.noFade<<" privateCache="<<row.cached
           <<" vs="<<std::hex<<row.vs<<" ps="<<row.ps<<std::dec<<'\n';
    w={};
}
} // namespace ef::vk
