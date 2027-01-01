#include "vulkan/runtime_state.h"
#include "frame.h"
#include "uid/damage_text.h"
#include "uid/layers.h"
#include "uid/service.h"
#include "game/lod_lock.h"
#include "game/camera.h"
#include "game/cloth_tune.h"
#include "game/voices.h"
#include "game/dance.h"
#include "game/login.h"
#include "game/dash.h"
#include "game/bone_rules.h"
#include "game/sounds.h"
#include "game/phone_layout.h"
#include "game/squad_fx.h"
#include "game/model_nodes.h"
#include "game/engine_material.h"
#include "game/effects.h"
#include "game/ink_look.h"
#include "game/script_state.h"
#include "game/crash_upload.h"
#include "game/controllers.h"
#include "hdr_output.h"
#include <iomanip>
#include <cstdio>
#include <algorithm>
#include <utility>

namespace ef::vk {
FrameActivity::Cpu Metrics::ThreadMeter::read(u32 thread) {
    if (id!=thread) {
        id=thread;
        primed=false;
        handle.reset(thread?OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,thread):nullptr);
        if (handle && GetProcessIdOfThread(handle.get())!=GetCurrentProcessId()) handle.reset();
    }
    FrameActivity::Cpu result;
    if (!handle) return result;
    FILETIME created{},exited{},kernel{},user{};
    ULONG64 clock{};
    if (!GetThreadTimes(handle.get(),&created,&exited,&kernel,&user) ||
        !QueryThreadCycleTime(handle.get(),&clock) || exited.dwHighDateTime || exited.dwLowDateTime) {
        primed=false;
        return result;
    }
    auto ticks=[](FILETIME t) {return (uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime;};
    const auto now=(ticks(kernel)+ticks(user))*100;
    if (primed && now>=ns && clock>=cycles) result={id,now-ns,clock-cycles};
    ns=now;
    cycles=clock;
    primed=true;
    return result;
}

FrameActivity Metrics::activity() {
    FrameActivity result;
    result.window=windowMeter.read(windowThread);
    // A hitch may contain no script at all. Keep observing the last
    // render thread until a different one actually records a script.
    result.render=renderMeter.read(drawThread?drawThread:renderMeter.id);
    IO_COUNTERS next{};
    const bool ok=GetProcessIoCounters(GetCurrentProcess(),&next)!=FALSE;
    if (ok && ioPrimed && next.ReadTransferCount>=lastIo.ReadTransferCount &&
        next.WriteTransferCount>=lastIo.WriteTransferCount) {
        result.io=true;
        result.readBytes=next.ReadTransferCount-lastIo.ReadTransferCount;
        result.writtenBytes=next.WriteTransferCount-lastIo.WriteTransferCount;
    }
    lastIo=next;
    ioPrimed=ok;
    return result;
}

void Metrics::note_kernel(std::string_view name,uint64_t ns) {
    if (ns<1'000'000 || ns<=kernelNs) return;
    kernelNs=ns;
    const auto count=std::min(kernel.size()-1,name.size());
    for (size_t i=0;i<count;++i) {
        const auto c=static_cast<unsigned char>(name[i]);
        kernel[i]=c>32 && c<127 && c!='='?char(c):'_';
    }
    kernel[count]=0;
}

void Metrics::finish_frame(u32 frame,uint64_t start,uint64_t end,char boundary,bool focused,u32 thread,uint64_t cycles,
                           const ComputeStats *compute) {
    FrameSample s{};
    s.frame=frame;
    s.start=start;
    if (end) s.activity=activity();
    if (firstIndexed && firstIndexed>=start && firstIndexed<=end) {
        s.firstIndexed=firstIndexed-start;
        s.indexThread=indexThread;
    }
    firstIndexed=0;
    indexThread=0;
    if ((s.kernelNs=std::exchange(kernelNs,0ull))!=0) s.kernel=kernel;
    s.elapsed=start && end>start?end-start:0;
    s.boundary=boundary;
    s.focused=focused;
    s.thread=thread;
    if (thread==lastThread && lastCycles && cycles>lastCycles) s.cycles=cycles-lastCycles;
    lastThread=thread;
    lastCycles=cycles;
    s.drawThread=std::exchange(drawThread,0u);
    if (firstDraw>=start && lastDraw<=end) {
        s.firstDraw=firstDraw-start;
        s.lastDraw=lastDraw-start;
    }
    firstDraw=lastDraw=0;
    s.driver=queues.take();
    auto through=computeReported;
    if (compute) through.add(*compute);
    s.compute=through.since(computeStart);
    computeStart=through;
    s.hash=hashCost.frame_delta();
    s.texture=textureHashCost.frame_delta();
    s.prepare=prepareCost.frame_delta();
    s.script=scriptCost.frame_delta();
    s.binding=bindCost.frame_delta();
    s.shader=gpuCost.frame_delta();
    s.ui=uiCost.frame_delta();
    s.input=inputCost.frame_delta();
    s.vm=presentScriptCost.frame_delta();
    s.menu=menuCost.frame_delta();
    s.menuWait=menuWait.frame_delta();
    s.menuSubmit=menuSubmit.frame_delta();
    s.lock=lockWait.frame_delta();
    s.pipeline=currentPipelines.original;
    s.firstUse=currentPipelines.firstUse;
    s.warmWait=warmWait.frame_delta();
    s.maintenance=maintenanceCost.frame_delta();
    s.report=reportCost.frame_delta();
    samplesByTime.add(s);
    finish_pipelines(frame,s.elapsed);
}

void Metrics::reset_frames() {
    // Discard any unfinished measurements from a previous device.
    computeReported=computeStart={};
    currentPipelines={};
    slowestPipelines={};
    windowMeter={};
    renderMeter={};
    windowThread=0;
    ioPrimed=false;
    finish_frame(0,0,0,0,false,0,0);
    samplesByTime={};
}

static void report_costs(std::ostream &log,FrameSamples &window,uint64_t now) {
    auto driver=[&](const QueueCosts::Snapshot &q) {
        log<<" submitCalls="<<q.submit.calls<<" submitMs="<<q.submit.total/1e6<<" submitMaxMs="<<q.submit.peak/1e6
           <<" presentCalls="<<q.present.calls<<" presentMs="<<q.present.total/1e6<<" presentMaxMs="<<q.present.peak/1e6
           <<" acquireMaxMs="<<q.acquire.peak/1e6<<" fenceMaxMs="<<q.fence.peak/1e6
           <<" semaphoreMaxMs="<<q.semaphore.peak/1e6
           <<" deviceIdleMaxMs="<<q.deviceIdle.peak/1e6<<" queueIdleMaxMs="<<q.queueIdle.peak/1e6;
    };
    log<<"queue driver measured="<<window.measured<<" focused="<<window.focused
       <<" over20="<<window.over20<<" focusedOver20="<<window.focusedOver20<<" over50="<<window.over50
       <<" focusedOver50="<<window.focusedOver50<<" focusedOver50Ms="<<window.focusedSlowNs/1e6
       <<" lateScript50="<<window.lateScript<<" lateScriptLeadMs="<<window.lateScriptNs/1e6
       <<" noScript50="<<window.noScript<<" driverWait50="<<window.longWait;
    driver(window.driver);
    log<<'\n';
    for (u32 i=0;i<window.kept;++i) {
        const auto &s=window.slow[i];
        log<<"slow frame="<<s.frame<<" intervalMs="<<s.elapsed/1e6<<" by="<<s.boundary<<" focus="<<s.focused
           <<" thread="<<s.thread<<" drawThread="<<s.drawThread;
        if (now>=s.start+s.elapsed) log<<" endAgoMs="<<(now-s.start-s.elapsed)/1e6;
        if (s.cycles) log<<" threadMcycles="<<s.cycles/1e6;
        auto cpu=[&](const char *label,FrameActivity::Cpu clock) {
            if (!clock.thread) return;
            log<<" "<<label<<"Thread="<<clock.thread<<" "<<label<<"CpuMs="<<clock.ns/1e6
               <<" "<<label<<"Mcycles="<<clock.cycles/1e6;
        };
        cpu("window",s.activity.window);
        cpu("render",s.activity.render);
        if (s.activity.io) log<<" processReadKB="<<s.activity.readBytes/1024
                              <<" processWriteKB="<<s.activity.writtenBytes/1024;
        if (s.indexThread) log<<" indexThread="<<s.indexThread<<" firstIndexedAtMs="<<s.firstIndexed/1e6;
        if (s.kernelNs) log<<" peakKernel="<<s.kernel.data()<<" peakKernelMs="<<s.kernelNs/1e6;
        // Queue calls are charged on return. A negative start offset
        // distinguishes calls that crossed the preceding boundary.
        auto at=[&](uint64_t t) {return (int64_t(t)-int64_t(s.start))/1e6;};
        if (s.driver.firstSubmit) log<<" firstSubmitAtMs="<<at(s.driver.firstSubmit);
        const auto &wait=s.driver.longest;
        if (wait.kind) log<<" driverOp="<<wait.kind<<" driverThread="<<wait.thread
                           <<" driverAtMs="<<at(wait.start)<<" driverMs="<<wait.ns/1e6;
        if (s.drawThread) log<<" firstScriptAtMs="<<s.firstDraw/1e6<<" lastScriptAtMs="<<s.lastDraw/1e6;
        driver(s.driver);
        log<<" decodeMs="<<s.compute.decode/1e6<<" imageWaitMs="<<s.compute.imageWait/1e6
           <<" computeWaitMs="<<s.compute.wait/1e6<<" privateSubmitMs="<<s.compute.submit/1e6
           <<" readbackMs="<<s.compute.readback/1e6;
        log<<" hashMs="<<s.hash/1e6<<" prepareMs="<<s.prepare/1e6<<" scriptMs="<<s.script/1e6
           <<" bindingMs="<<s.binding/1e6<<" shaderMs="<<s.shader/1e6<<" uiMs="<<s.ui/1e6
           <<" inputMs="<<s.input/1e6<<" vmMs="<<s.vm/1e6<<" menuMs="<<s.menu/1e6
           <<" menuWaitMs="<<s.menuWait/1e6<<" menuSubmitMs="<<s.menuSubmit/1e6<<" lockMs="<<s.lock/1e6
           <<" pipelineMs="<<s.pipeline/1e6<<" firstUseMs="<<s.firstUse/1e6<<" warmWaitMs="<<s.warmWait/1e6
           <<" maintenanceMs="<<s.maintenance/1e6<<" reportMs="<<s.report/1e6<<" textureMs="<<s.texture/1e6<<'\n';
    }
    window={};
}

void log_frame() {
    using namespace std::chrono;
    const auto now = steady_clock::now();
    if (now - rt->last < seconds(10)) return;
    SYSTEMTIME local{};
    GetLocalTime(&local);
    Timing::Measure reportTime{rt->metrics.reportCost};
    rt->graphicsCache.checkpoint(rt->device,rt->log,GetTickCount64());
    const auto &settings=rt->diagnostics;
    if (settings.enabled && settings.features) {
        uid::report(rt->log);
        damage_text::report(rt->log);
        layers::report(rt->log);
        lod::report(rt->log);
        camera::report(rt->log);
        squad::report(rt->log);
        dance::report(rt->log);
        nodes::report(rt->log);
        rules::report(rt->log);
        materials::report(rt->log);
        effects::report(rt->log);
        ink::report(rt->log);
        state::report(rt->log);
        sounds::report(rt->log);
        cloth::report(rt->log);
        voices::report(rt->log);
        phone::report(rt->log);
        login::report(rt->log);
        dash::report(rt->log);
        controllers::report(rt->log);
        crash_upload::report(rt->log);
        hdr_report(rt->log);
    }
    // Drain the interval counters even when output is off. A later report
    // must never attribute a silent interval to the following ten seconds.
    std::ostream muted(nullptr);
    std::ostream &out=settings.enabled && settings.statistics?rt->log:muted;
    auto frames=rt->frame-rt->lastFrame;
    rt->lastFrame=rt->frame;
    const auto secondsElapsed=duration<double>(now-rt->last).count();
    const auto presented=rt->metrics.presents.exchange(0);
    std::string deltas;
    const auto measured=rt->frameTimes.intervals.size();
    const auto [median,p95,p99,low1]=rt->frameTimes.report(
        settings.enabled && settings.statistics && settings.slow?&deltas:nullptr);
    char timestamp[16]{};
    std::snprintf(timestamp,sizeof(timestamp),"%02u:%02u:%02u.%03u",unsigned(local.wHour),unsigned(local.wMinute),
                  unsigned(local.wSecond),unsigned(local.wMilliseconds));
    out<<"game fps="<<frames/secondsElapsed<<" presents/s="<<presented/secondsElapsed
           <<" game frame ms p50="<<median<<" p95="<<p95<<" p99="<<p99<<" gameLow1Fps="<<low1
           <<" localEnd="<<timestamp<<'\n';
    if (!deltas.empty()) out<<"game intervals count="<<measured<<" deltasNs="<<deltas<<'\n';
    const auto vertexNs=rt->scripts.stats().vertexNs;
    const auto lastVertexNs=std::exchange(rt->metrics.lastVertexNs,vertexNs);
    out<<"game frames="<<frames<<" clock="<<(rt->clock.markerSeen?"reflex":rt->clock.submitSeen?"submit":"present")
           <<" seconds="<<secondsElapsed
           <<" ms/frame hash="<<rt->metrics.hashCost.per(frames)<<" inputs="<<rt->metrics.prepareCost.per(frames)
           <<" script="<<rt->metrics.scriptCost.per(frames)
           <<" binding="<<rt->metrics.bindCost.per(frames)<<" shader(included)="<<rt->metrics.gpuCost.per(frames)
           <<" UI="<<rt->metrics.uiCost.per(frames)<<" hashKB="<<std::exchange(rt->metrics.hashBytes,0ull)/1024/std::max(1u,frames)
           <<" uploadKB="<<std::exchange(rt->metrics.streamBytes,0ull)/1024/std::max(1u,frames)
           <<" constantKB="<<std::exchange(rt->metrics.constantBytes,0ull)/1024/std::max(1u,frames)
           <<" storageKB="<<std::exchange(rt->metrics.storageBytes,0ull)/1024/std::max(1u,frames)
           <<" bufferRefs="<<std::exchange(rt->metrics.directBufferRefs,0ull)
           <<" refKB="<<std::exchange(rt->metrics.directBufferBytes,0ull)/1024/std::max(1u,frames)
           <<" reusedZeroKB="<<std::exchange(rt->metrics.reusedZeros,0ull)/1024/std::max(1u,frames)
           <<" reusedBlockKB="<<std::exchange(rt->metrics.reusedBlocks,0ull)/1024/std::max(1u,frames)
           <<" mirrorKB="<<rt->mirrors.memory()/1024
           <<" menus="<<std::exchange(rt->metrics.painted,0ull)<<" menuCPU="<<rt->metrics.menuCost.per(frames)
           <<" recorded="<<std::exchange(rt->metrics.menuRecordings,0ull)<<" replayed="<<std::exchange(rt->metrics.menuReplays,0ull)
           <<" refreshed="<<std::exchange(rt->metrics.menuRefreshes,0ull)
           <<" spare="<<std::exchange(rt->metrics.menuSpare,0ull)<<" saturated="<<std::exchange(rt->metrics.menuSaturated,0ull)
           <<" menuWait(included)="<<rt->metrics.menuWait.per(frames)<<" menuSubmit(included)="<<rt->metrics.menuSubmit.per(frames)
           <<" input(included)="<<rt->metrics.inputCost.per(frames)
           <<" presentVM(included)="<<rt->metrics.presentScriptCost.per(frames)
           <<" vertices(included)="<<double(vertexNs-std::min(vertexNs,lastVertexNs))/(std::max(1u,frames)*1e6)<<'\n';
    rt->last = now;
    out << "scripts=" << rt->metrics.scripted.exchange(0) << " fallback="<<rt->metrics.fallback.exchange(0)
        <<" dispatches="<<rt->scripts.stats().dispatches<<" errors="<<rt->scripts.stats().errors<<" ";
    out << "unavailableTextures="<<rt->scripts.stats().missingTextures<<" presents=" << presented << " indexed=" << rt->metrics.draws.exchange(0)
        << " hashed=" << rt->metrics.tested.exchange(0) << " skipped=" << rt->metrics.skipped.exchange(0)
        << " replaced=" << rt->metrics.replaced.exchange(0) << " unavailable=" << rt->metrics.unavailable.exchange(0)
        << " unmapped=" << rt->metrics.unmapped.exchange(0) << '\n';
    if (out) out<<rt->scripts.diagnostics(5);
    const auto &script=rt->scripts.stats();
    if (script.features.shape) out<<"native shape totals built="<<script.shapeBuilds
        <<" reused="<<script.shapeReuses<<'\n';
    if (script.vertexReads) out<<"native vertex totals reads="<<script.vertexReads
        <<" shared="<<script.vertexShared<<" MiB="<<script.vertexBytes/1048576<<'\n';
    if (script.features.identity) out<<"native identity totals original="<<script.identityOriginal
        <<" ambiguous="<<script.identityAmbiguous<<" recycled="<<script.identityRecycled<<'\n';
    if (script.features.skeleton) out<<"native rig totals imports="<<script.skeletonImports
        <<" reused="<<script.skeletonReuses<<" rejected="<<script.skeletonFallbacks
        <<" retained="<<script.poseKeeps<<'\n';
    if (script.features.skeletonRetarget) out<<"native rig retarget palettes="<<script.retargets
        <<" space="<<(script.retargetMeshSpace?"mesh":"character")<<" hips="<<script.retargetTravel<<'\n';
    if (rt->metrics.nativeDraws || rt->metrics.emissions || rt->metrics.unavailableGlow ||
        rt->metrics.glowMisses.has_auxiliary()) {
        out<<"nativeDraws="<<std::exchange(rt->metrics.nativeDraws,0ull)
               <<" nativeGlow="<<std::exchange(rt->metrics.emissions,0ull)
               <<" unavailableGlow="<<std::exchange(rt->metrics.unavailableGlow,0ull);
        rt->metrics.glowMisses.append(out);
        out<<'\n';
    }
    if (rt->metrics.edits || rt->metrics.unavailableEdits || rt->metrics.unavailableDissolves)
        out<<"draw edits="<<std::exchange(rt->metrics.edits,0ull)
               <<" unavailable="<<std::exchange(rt->metrics.unavailableEdits,0ull)
               <<" dissolved="<<std::exchange(rt->metrics.dissolved,0ull)
               <<" undissolved="<<std::exchange(rt->metrics.unavailableDissolves,0ull)<<'\n';
    static Scripts::TransitionCount transitions;
    if (const auto now=rt->scripts.transitions();now!=transitions) {
        transitions=now;
        out<<"transitions sections="<<now.declared<<" running="<<now.running<<" started="<<now.started<<'\n';
    }
    if (rt->metrics.noFade) out<<"nativeNoFade="<<std::exchange(rt->metrics.noFade,0ull)<<'\n';
    if (rt->metrics.screenFade || rt->metrics.screenOpacity || rt->metrics.screenCoverage)
        out<<"visible modules distance="<<std::exchange(rt->metrics.screenFade,0u)
               <<" opacity="<<std::exchange(rt->metrics.screenOpacity,0u)
               <<" coverage="<<std::exchange(rt->metrics.screenCoverage,0u)<<'\n';
    if (rt->metrics.ttlRequests || rt->metrics.ttlDepthCopies)
        out<<"TTL requests="<<std::exchange(rt->metrics.ttlRequests,0ull)
               <<" lit="<<std::exchange(rt->metrics.ttlLit,0ull)
               <<" compatibleTargets="<<std::exchange(rt->metrics.ttlLayers,0ull)
               <<" matchingDepthCopies="<<std::exchange(rt->metrics.ttlDepthCopies,0ull)
               <<" storedInputs="<<std::exchange(rt->metrics.ttlInputs,0ull)
               <<" estimatedFits="<<std::exchange(rt->metrics.ttlBudgetFits,0ull)
               <<" limited="<<std::exchange(rt->metrics.ttlBudgetLimited,0ull)<<'\n';
    if (rt->metrics.ttlIneligible || rt->metrics.ttlPipelineMiss || rt->metrics.ttlResourceMiss ||
        rt->metrics.ttlArmed || rt->metrics.ttlCommitted || rt->metrics.ttlKept)
        out<<"TTL replay armed="<<std::exchange(rt->metrics.ttlArmed,0ull)
               <<" composed="<<std::exchange(rt->metrics.ttlCommitted,0ull)
               <<" opaque="<<std::exchange(rt->metrics.ttlKept,0ull)
               <<" ineligible="<<std::exchange(rt->metrics.ttlIneligible,0ull)
               <<" pipeline="<<std::exchange(rt->metrics.ttlPipelineMiss,0ull)
               <<" resources="<<std::exchange(rt->metrics.ttlResourceMiss,0ull)<<'\n';
    if (rt->metrics.cutouts || rt->metrics.unavailableCutouts || rt->metrics.discardMaps) {
        out<<"cutouts="<<std::exchange(rt->metrics.cutouts,0ull)<<" unavailableCutouts="
               <<std::exchange(rt->metrics.unavailableCutouts,0ull)
               <<" discardMaps="<<std::exchange(rt->metrics.discardMaps,0ull);
        rt->metrics.cutoutMisses.append(out);
        out<<'\n';
    }
    if (rt->metrics.rainSamples || rt->metrics.rainMaps || rt->metrics.unavailableRain)
        out<<"rainMaps="<<std::exchange(rt->metrics.rainMaps,0ull)
               <<" rainSamples="<<std::exchange(rt->metrics.rainSamples,0ull)
               <<" unavailableRain="<<std::exchange(rt->metrics.unavailableRain,0ull)<<'\n';
    const auto compute=rt->kernels.take_stats();
    rt->metrics.computeReported.add(compute);
    if (compute.batches || compute.localSingles)
        out<<"compute batches="<<compute.batches<<" deviceLocal="<<compute.localBatches
           <<" avoidedSubmissions="<<compute.mergedDispatches<<" deviceSingles="<<compute.localSingles
           <<" singleUploadKB="<<compute.localSingleBytes/1024<<'\n';
    constexpr double MiB=1024.0*1024;
    out<<"memory MiB usage="<<rt->budget.usage/MiB<<" budget="<<rt->budget.limit/MiB
           <<" peak="<<rt->budget.peak/MiB<<" capacity="<<rt->budget.capacity/MiB
           <<" computeScratch="<<compute.localCapacity/MiB
           <<" fileImages="<<compute.fileBytes/MiB<<" peakFileImages="<<compute.peakFileBytes/MiB
           <<" sharedFiles="<<compute.fileShares<<" evictedFiles="<<compute.evictedFiles
           <<" released="<<compute.evictedBytes/MiB
           <<" reusedImages="<<compute.reusedImages<<" changedImages="<<compute.changedImages
           <<" sharedUsage="<<rt->budget.shared/MiB<<" placedOnCard="<<rt->metrics.cardBytes/MiB
           <<" composed="<<compute.composedBytes/MiB<<" composedImages="<<compute.composedImages
           <<" parked="<<compute.parkedBytes/MiB<<" parkedImages="<<compute.parkedImages
           <<" parks="<<compute.parks<<" restores="<<compute.restores
           <<" restoreMs="<<compute.restoreNs/1e6<<" longestRestoreMs="<<compute.longestRestoreNs/1e6
           <<" tiledImages="<<compute.tiledImages<<" tiledSaved="<<compute.tiledSaved/MiB
           <<" tileMoves="<<compute.tileMoves<<" tileWorkerMs="<<compute.tileNs/1e6<<'\n';
    if (compute.videos || compute.videoImages)
        out<<"videos playing="<<compute.videos<<" pictures="<<compute.videoPictures<<" late="<<compute.videoLate
               <<" images="<<compute.videoImages<<" MiB="<<compute.videoBytes/MiB<<" uploadMiB="<<compute.videoStaging/MiB<<'\n';
    const auto perFrame=1.0/std::max(1u,frames);
    if (compute.compiled || compute.shared || compute.precompiled || compute.reloadHits || compute.decoded ||
        compute.transparentClears || compute.warmImages || rt->metrics.graphicsSetup.ns) {
        out<<"setup interval ms HLSL="<<compute.compileNs/1e6<<" compiled="<<compute.compiled
               <<" shared="<<compute.shared<<" computePipelines="<<compute.pipelineNs/1e6
               <<" firstUse="<<compute.firstUseNs/1e6<<" precompiled="<<compute.precompiled
               <<" moduleHits="<<compute.moduleHits<<" background="<<compute.backgroundNs/1e6
               <<" graphicsSetup="<<rt->metrics.graphicsSetup.per(1)<<" patch(included)="<<rt->metrics.patchCost.per(1)
               <<" textureDecode="<<compute.decodeNs/1e6<<" images="<<compute.decoded
               <<" warmImages="<<compute.warmImages<<" warmWaitMs="<<compute.warmWaitNs/1e6
               <<" transparentClears="<<compute.transparentClears
               <<" reducedImages="<<compute.reducedImages<<" reloadHits="<<compute.reloadHits<<'\n';
    }
    auto &m=rt->metrics;
    if (m.poseDeferred || m.poseActivated)
        out<<"pose batches deferred="<<std::exchange(m.poseDeferred,0ull)
               <<" activated="<<std::exchange(m.poseActivated,0ull)<<'\n';
    if (m.customBuilt || m.customRejected || m.customDraws || m.customKept)
        out<<"custom graphics built="<<std::exchange(m.customBuilt,0ull)
               <<" rejected="<<std::exchange(m.customRejected,0ull)
               <<" recorded="<<std::exchange(m.customDraws,0ull)
               <<" retainedMesh="<<std::exchange(m.customKept,0ull)<<'\n';
    if (m.privateDraws || m.privateHits || m.privateMisses) {
        out<<"private passes submissions="<<std::exchange(m.privateDraws,0ull)
               <<" reused="<<std::exchange(m.privateHits,0ull)
               <<" rejected="<<std::exchange(m.privateMisses,0ull)
               <<" waitMs="<<m.privateWait.per(1)<<'\n';
    }
    if (m.indirectCalls) {
        const auto miss=std::exchange(m.indirectMiss,{});
        out<<"indirect calls="<<std::exchange(m.indirectCalls,0ull)<<" known="<<std::exchange(m.indirectKnown,0ull)
               <<" expandedDraws="<<std::exchange(m.indirectDraws,0ull)<<" unresolved="<<std::exchange(m.indirectUnresolved,0ull)
               <<" drawIndex="<<std::exchange(m.indirectDrawIndex,0ull)
               <<" state="<<miss.state<<" counter="<<miss.counter<<" writable="<<miss.writable
               <<" usage="<<miss.usage<<" noWrites="<<miss.noWrites<<" unknownBytes="<<miss.unknownBytes
               <<" partial="<<miss.partial<<" preserved="<<miss.preserved
               <<" shaderSkips="<<miss.shaderSkips<<" shaderRecords="<<miss.shaderRecords<<'\n';
    }
    if (m.deferred || m.immediate || m.builtVariants || m.failedVariants || m.variantFirstUse.ns)
        out<<"variants deferred="<<std::exchange(m.deferred,0ull)<<" immediate="<<std::exchange(m.immediate,0ull)
               <<" candidates="<<std::exchange(m.possibleVariants,0ull)<<" built="<<std::exchange(m.builtVariants,0ull)
               <<" failed="<<std::exchange(m.failedVariants,0ull)<<" createMs="<<m.variantCost.per(1)
               <<" longestMs="<<std::exchange(m.longestVariantNs,0ull)/1e6
               <<" firstDrawMs="<<m.variantFirstUse.per(1)<<" firstPatchMs="<<m.variantPatch.per(1)<<'\n';
    if (settings.enabled && settings.slow) report_costs(rt->log,m.samplesByTime,
        duration_cast<nanoseconds>(now.time_since_epoch()).count());
    else m.samplesByTime={};
    if (m.warmQueued || m.warmHits || m.warmWaits || m.warmMisses || m.warmFailed ||
        m.warmEvicted || m.warmLate || m.warmThrottled || m.warmQueueFull)
        out<<"prewarm queued="<<std::exchange(m.warmQueued,0u)<<" ready="<<std::exchange(m.warmHits,0u)
               <<" waited="<<std::exchange(m.warmWaits,0u)<<" waitMs="<<m.warmWait.per(1)
               <<" takenOver="<<std::exchange(m.warmMisses,0u)<<" failed="<<std::exchange(m.warmFailed,0u)
               <<" evicted="<<std::exchange(m.warmEvicted,0u)<<" late="<<std::exchange(m.warmLate,0u)
               <<" throttled="<<std::exchange(m.warmThrottled,0u)<<" queueFull="<<std::exchange(m.warmQueueFull,0u)<<'\n';
    rt->graphicsCache.report(out);
    // Driver calls on game threads can overlap. These are costs observed
    // during the longest game frame, not a partition of its wall time.
    if (m.driverFrames)
        out<<"pipeline interval frames="<<std::exchange(m.driverFrames,0u)
               <<" over16ms="<<std::exchange(m.driverSlowFrames,0u)
               <<" driverMs="<<std::exchange(m.driverNs,0ull)/1e6
               <<" editedOnlyMs="<<std::exchange(m.driverEditedNs,0ull)/1e6
               <<" longestCallMs="<<std::exchange(m.driverMaxNs,0ull)/1e6<<'\n';
    const auto slow=std::exchange(m.slowestPipelines,{});
    if (settings.enabled && settings.slow && slow.interval) rt->log<<"slowest frame="<<slow.frame<<" intervalMs="<<slow.interval/1e6
        <<" gamePipelineMs="<<slow.original/1e6<<" setupMs="<<slow.setup/1e6<<" firstDrawMs="<<slow.firstUse/1e6
        <<" gameCalls="<<slow.calls<<" gamePipelines="<<slow.pipelines<<" longestGameMs="<<slow.longest/1e6
        <<" gameCache="<<slow.gameCache<<" privateCache="<<slow.privateCache<<" editedPipelines="<<slow.edited
        <<" editedPrivate="<<slow.editedPrivate<<" editedOnlyMs="<<slow.editedOnly/1e6<<" mixedMs="<<slow.mixed/1e6<<'\n';
    out<<"draw lock waits="<<std::exchange(rt->metrics.lockStalls,0ull)<<" ms/frame="<<rt->metrics.lockWait.per(frames)
           <<" longestMs="<<std::exchange(rt->metrics.longestLockNs,0ull)/1e6<<'\n';
    if (compute.samples) out<<"compute samples="<<compute.samples
        <<" GPU us/sample="<<compute.sampledGpuNs/compute.samples/1000
        <<" CPU fence us/sample="<<double(compute.sampledWaitNs)/compute.samples/1000<<'\n';
    auto &mesh=rt->meshes;
    out<<"mesh hits="<<std::exchange(mesh.hits,0ull)<<" residentKB="<<mesh.bytes/1024
           <<" residentUploadKB/frame="<<std::exchange(mesh.uploaded,0ull)*perFrame/1024
           <<" streamedKB/frame="<<std::exchange(mesh.streamed,0ull)*perFrame/1024
           <<" indexHits="<<std::exchange(mesh.indexHits,0ull)<<" scans="<<std::exchange(mesh.indexChecks,0ull)
           <<" fileUploadKB="<<std::exchange(rt->uploads.uploaded,0ull)/1024
           <<" sharedMeshes="<<std::exchange(rt->uploads.shared,0ull)
           <<" sharedMeshKB="<<std::exchange(rt->uploads.sharedBytes,0ull)/1024
           <<" reloadHits="<<std::exchange(rt->uploads.reused,0ull)
           <<" reloadSavedKB="<<std::exchange(rt->uploads.savedBytes,0ull)/1024
           <<" reloadChanged="<<std::exchange(rt->uploads.changed,0ull)<<'\n';
    const auto coreNs=rt->scripts.stats().coreNs;
    const auto previous=std::exchange(rt->metrics.lastCoreNs,coreNs);
    out<<"compute CPU ms/frame submit="<<compute.submitNs*perFrame/1e6
           <<" fence="<<compute.waitNs*perFrame/1e6<<" imageFence="<<compute.imageWaitNs*perFrame/1e6
           <<" core="<<(coreNs-std::min(coreNs,previous))*perFrame/1e6
           <<" readback="<<compute.readbackNs*perFrame/1e6<<" readbackKB="<<compute.readbackBytes*perFrame/1024
           <<" interval GPU="<<compute.dispatches<<" images="<<compute.images<<" small="<<compute.small
           <<" cpuHead="<<compute.cpuHead<<" gpuHead="<<compute.gpuHead
           <<" cpuWeighted="<<compute.cpuWeighted<<" gpuWeighted="<<compute.gpuWeighted
           <<" cpuShape="<<compute.cpuShape<<" zeroShape="<<compute.zeroShape<<" gpuShape="<<compute.gpuShape
           <<" repacked="<<compute.repacked<<" reusedDispatches="<<compute.replays<<"/"<<compute.comparisons
           <<" hostReplays="<<compute.directReplays<<" replayCopyKB/frame="<<compute.replayBytes*perFrame/1024
           <<" staticUploads="<<compute.staticUploads<<" staticHits="<<compute.staticHits
           <<" savedKB/frame="<<compute.staticBytesSaved*perFrame/1024
           <<" sparseUploads="<<compute.sparseUploads<<" sparseHits="<<compute.sparseHits
           <<" sparseSavedKB/frame="<<compute.sparseBytesSaved*perFrame/1024
           <<" inputKB/frame="<<compute.inputBytes*perFrame/1024<<" trimmedKB/frame="<<compute.trimmedBytes*perFrame/1024<<'\n';
    std::vector<std::pair<uint64_t,std::string>> costs;
    for (auto &[name,c]:rt->metrics.costs) costs.emplace_back(c.ns,name);
    std::sort(costs.rbegin(),costs.rend());
    out<<"snapshot hits="<<std::exchange(rt->metrics.cacheHits,0ull)<<" vertexAliases="<<std::exchange(rt->metrics.aliasBindings,0ull)
           <<" sharedConstants="<<std::exchange(rt->metrics.sharedConstants,0ull)<<" patched="<<rt->metrics.patched
           <<" patch failures="<<rt->metrics.patchFailed<<"; shader CPU ms/frame and interval calls:";
    for (size_t i=0;i<std::min<size_t>(costs.size(),6);++i) {
        auto &[ns,name]=costs[i];
        out<<" "<<name<<" "<<double(ns)/1e6/std::max(1u,frames)<<"ms/"<<rt->metrics.costs[name].calls;
    }
    rt->metrics.costs.clear();
    out<<'\n';
    std::vector<std::pair<u32,std::string>> reasons;
    for(auto &[why,n]:rt->metrics.reasons) reasons.emplace_back(n,why);
    std::sort(reasons.rbegin(),reasons.rend());
    for(size_t i=0;i<std::min<size_t>(reasons.size(),10);++i)
        out<<"fallback "<<reasons[i].first<<" x "<<reasons[i].second<<'\n';
    rt->metrics.reasons.clear();
    if (rt->metrics.setsBuilt || rt->metrics.effectsBuilt)
        out<<"graphics sets built="<<std::exchange(rt->metrics.setsBuilt,0ull)
            <<" reused="<<std::exchange(rt->metrics.setsReused,0ull)<<" FX built="<<std::exchange(rt->metrics.effectsBuilt,0ull)
            <<" reused="<<std::exchange(rt->metrics.effectsReused,0ull)<<'\n';
    if (rt->desc.spanningWrites || rt->desc.spanningCopies || rt->desc.spanningTemplates)
        out<<"cross-binding updates writes="<<std::exchange(rt->desc.spanningWrites,0u)
            <<" copies="<<std::exchange(rt->desc.spanningCopies,0u)
            <<" templates="<<std::exchange(rt->desc.spanningTemplates,0u)<<'\n';
    if (rt->metrics.textureHashBytes || rt->metrics.gameImagesRead)
        out<<"texture uploads KB="<<std::exchange(rt->metrics.textureHashBytes,0ull)/1024
               <<" hash ms="<<rt->metrics.textureHashCost.per(1)<<" restored views="<<std::exchange(rt->metrics.gameImagesRead,0ull)<<'\n';
    if (rt->desc.retainedUploads || rt->desc.retainedHits || rt->desc.staleUploads ||
        rt->desc.pendingSources || rt->desc.missingStaging || rt->desc.reclaimedBytes)
        out<<"texture sources retainedKB="<<rt->desc.retainedBytes/1024
               <<" saved="<<std::exchange(rt->desc.retainedUploads,0ull)
               <<" hits="<<std::exchange(rt->desc.retainedHits,0ull)
               <<" stale="<<std::exchange(rt->desc.staleUploads,0ull)
               <<" pending="<<std::exchange(rt->desc.pendingSources,0ull)
               <<" stagingGone="<<std::exchange(rt->desc.missingStaging,0ull)
               <<" reclaimedKB="<<std::exchange(rt->desc.reclaimedBytes,0ull)/1024<<'\n';
    if (rt->metrics.checkedWindows || rt->metrics.unavailableWindows)
        out<<"instance windows checked="<<std::exchange(rt->metrics.checkedWindows,0u)
            <<" changed="<<std::exchange(rt->metrics.changedWindows,0u)<<" unavailable="<<std::exchange(rt->metrics.unavailableWindows,0u)<<'\n';
    auto &clock=rt->clock;
    out<<"frame submissions scripts="<<std::exchange(clock.batches,0u)
           <<" signalled="<<std::exchange(clock.signalled,0u)
           <<" beforeNextDraw="<<std::exchange(clock.handoffs,0u)
           <<" presentsDuringRecording="<<std::exchange(clock.duringRecording,0u)
           <<" earlierBatches="<<std::exchange(clock.late,0u)<<'\n';
    // Make the complete report visible with a single explicit flush.
    if (settings.enabled) rt->log.flush();
    // The rows of one sample take several milliseconds of recording time.
    // Three after a start and then one a minute describe a scene well enough.
    if (const auto report=rt->metrics.reports++;settings.sampling() && !rt->metrics.sampleStart && (report<3 || report%6==0))
        rt->metrics.sampleStart=rt->frame+1;
}
} // namespace ef::vk
