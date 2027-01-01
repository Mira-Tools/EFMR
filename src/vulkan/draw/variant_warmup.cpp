#include "variant_prediction.h"
#include "variant_warmup.h"
#include "pipeline_recipe.h"
#include "depth_cutout.h"
#include "edit_variants.h"
#include "variant_build.h"
#include "variant_profile.h"
#include "vulkan/runtime_state.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <thread>

namespace ef::vk {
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
    VariantRequest request{};
    // Only script or generated depth variants need extra reflection.
    std::unique_ptr<const Interface> reflection;
    std::shared_ptr<const std::vector<ShaderRule>> rules;
    bool depth{},forward{};
    std::unique_ptr<const EditSource> edit;
    unsigned priority{};

    ~WarmVariant() { if (pipeline) api.DestroyPipeline(device,pipeline,nullptr); }

    // Only read immutable snapshot fields. Do not borrow the game's handles,
    // the VM, or a shader's mutable replica/variant map across a reload.
    void compile() {
        auto info=recipe->snapshot.info;
        info.layout=edit || request.effect()?layout->extended:layout->layout;
        WideVertexInput input;
        if (request.wide) input.apply(info,stride);
        struct Modules {
            VkDevice device;
            std::array<VkPipelineShaderStageCreateInfo,2> stages{};
            ~Modules() {
                for (const auto &s:stages) if (s.module) api.DestroyShaderModule(device,s.module,nullptr);
            }
        } local{device};
        DepthProgram program;
        EditProgram edited;
        if (edit) {
            std::string error;
            edited=edit_program(*edit,error);
            if (edited.pixel.empty()) return;
            info.stageCount=2;
        } else if (depth) {
            program=depth_program(*recipe,*reflection,layout->extras,forward);
            if (program.fragment.empty()) return;
            info.stageCount=2;
        }
        for (u32 i=0;i<info.stageCount;++i) {
            auto &stage=local.stages[i];
            if (i<recipe->snapshot.info.stageCount) stage=info.pStages[i];
            else {
                stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                stage.stage=VK_SHADER_STAGE_FRAGMENT_BIT;
                stage.pName="main";
            }
            // Only destroy modules created by this worker, including on a failed patch.
            stage.module=nullptr;
            const bool pixel=stage.stage==VK_SHADER_STAGE_FRAGMENT_BIT;
            std::span<const u32> words;
            Patched patch;
            if (edit && (pixel || !edited.vertex.empty())) words=pixel?edited.pixel:edited.vertex;
            else if (!edit && (request.effect() || request.noFade) && pixel) {
                std::string error;
                std::optional<u32> fade;
                if (depth) patch=material_fragment(program.fragment,layout->extras,request.mode,error);
                else patch=variant_fragment(*recipe->sources[i],request.effect()?layout->extras:0,
                    request.mode,request.rain,request.noFade,fade,error,reflection.get(),rules.get());
                if (patch.words.empty()) return;
                words=patch.words;
            } else if (forward) words=program.vertex;
            else words=recipe->sources[i]->original;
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
    std::shared_ptr<const std::vector<ShaderRule>> capturedRules;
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
            job->reflection.reset();
            job->rules.reset();
            job->edit.reset();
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

    WarmAdmission schedule(const GraphicsPipeline &g,VariantRequest request,unsigned priority,std::shared_ptr<WarmVariant> &out) {
        auto job=std::make_shared<WarmVariant>();
        job->recipe=g.recipe;
        job->layout=g.layout;
        job->stride=g.stride[2];
        job->request=request;
        std::lock_guard lock(mutex);
        return enqueue(std::move(job),&g,priority,out);
    }
    WarmAdmission schedule(EditSource source,unsigned priority,std::shared_ptr<WarmVariant> &out) {
        auto job=std::make_shared<WarmVariant>();
        job->recipe=source.recipe;
        job->layout=source.layout;
        job->stride=source.stride;
        job->request={source.key.mode,source.key.wide,source.key.rain,source.key.noFade};
        job->edit=std::make_unique<const EditSource>(std::move(source));
        std::lock_guard lock(mutex);
        return enqueue(std::move(job),nullptr,priority,out);
    }
    // Under the mutex. `g` is given for the game's own variants.
    WarmAdmission enqueue(std::shared_ptr<WarmVariant> job,const GraphicsPipeline *g,unsigned priority,
                          std::shared_ptr<WarmVariant> &out) {
        std::shared_ptr<WarmVariant> dropped;
        size_t replace=capacity;
        if (queue.size()>=queueLimit)
            std::erase_if(queue,[](const auto &work){return !work.retire && work.job.expired();});
        if (queue.size()>=queueLimit) {
            if (priority>queue.back().priority && (dropped=queue.back().job.lock())) {
                const auto slot=std::find_if(unclaimed.begin(),unclaimed.end(),[&](const auto &w){return w.lock()==dropped;});
                if (slot!=unclaimed.end()) replace=size_t(slot-unclaimed.begin());
            }
            if (replace==capacity) {++rt->metrics.warmQueueFull;return WarmAdmission::Full;}
        }
        std::shared_ptr<WarmVariant> retire;
        if (!dropped && unclaimed.size()>=capacity) {
            std::erase_if(unclaimed,[](const auto &job){return job.expired();});
            if (unclaimed.size()>=capacity) {
                auto slot=victim(priority);
                if (slot==unclaimed.end()) {++rt->metrics.warmThrottled;return WarmAdmission::Throttled;}
                retire=slot->lock();
                replace=size_t(slot-unclaimed.begin());
            }
        }
        job->device=rt->device;
        job->cache=rt->graphicsCache.handle;
        const auto &request=job->request;
        if (!g) {
            // Its source already holds all that the program needs.
        } else if (request.mode==FragmentMode::Script) {
            const auto &rules=rt->scripts.shader_rules();
            if (!capturedRules || *capturedRules!=rules)
                capturedRules=std::make_shared<const std::vector<ShaderRule>>(rules);
            job->rules=capturedRules;
            job->reflection=std::make_unique<const Interface>(g->ps);
        } else if (request.depth(*g)) {
            job->depth=true;
            job->forward=!g->vs.outputFormat[0];
            job->reflection=std::make_unique<const Interface>(g->vs);
        }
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
        return WarmAdmission::Accepted;
    }
};

WarmAdmission schedule_warm(const GraphicsPipeline &g,VariantRequest request,unsigned priority,
                            std::shared_ptr<WarmVariant> &out) {
    auto &warmer=rt->variantWarmer;
    if (!warmer) warmer=std::make_shared<VariantWarmer>();
    return warmer->schedule(g,request,priority,out);
}

std::shared_ptr<WarmVariant> warm_program(EditSource source) {
    auto &warmer=rt->variantWarmer;
    if (!warmer) warmer=std::make_shared<VariantWarmer>();
    std::shared_ptr<WarmVariant> out;
    // Ahead of plain guesses, behind what earlier sessions really used.
    warmer->schedule(std::move(source),2,out);
    return out;
}
WarmState warm_state(const std::shared_ptr<WarmVariant> &pending) {
    switch (pending->state.load()) {
    case WarmVariant::Queued:case WarmVariant::Building:return WarmState::Pending;
    case WarmVariant::Complete:return pending->pipeline?WarmState::Ready:WarmState::Failed;
    default:return WarmState::Lost;
    }
}

VkPipeline claim_warm(std::shared_ptr<WarmVariant> &pending,WarmClaim &claim,const GraphicsPipeline *owner) {
    if (!pending) return {};
    auto job=std::move(pending);
    if (owner) {
        // Mesh/UV evidence is still checked by the draw. The same pure
        // generator feeds both paths. Reject a different forwarding route.
        const auto mode=job->request.mode;
        const bool derived=(mode==FragmentMode::Cutout || mode==FragmentMode::TranslucentShadow) &&
                           owner->recipe->depthFragment;
        if (owner->recipe!=job->recipe || owner->layout!=job->layout || derived!=job->depth ||
            (derived && bool(owner->recipe->depthVertex)!=job->forward)) {
            claim.reason="changed";
            return {};
        }
    }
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

VkPipeline take_warmed(std::shared_ptr<WarmVariant> &pending) {
    WarmClaim claim;
    return claim_warm(pending,claim);
}
} // namespace ef::vk
