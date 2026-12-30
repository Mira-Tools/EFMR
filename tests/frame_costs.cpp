#include "vulkan/runtime_state.h"
#include <iostream>
#include <thread>

using namespace ef::vk;
#define CHECK(expr) do { if (!(expr)) {std::cerr<<"Failed line "<<__LINE__<<": "<<#expr<<"\n";return 1;} } while(0)

int main() {
    Metrics m;
    auto &window=m.samplesByTime;
    m.windowThread=GetCurrentThreadId();
    m.scriptCost.ns=900;
    ef::ComputeStats stats;
    stats.decodeNs=1000;
    stats.waitNs=2000;
    m.finish_frame(1,0,100,'P',true,1,110,&stats);
    CHECK(!window.measured && !window.kept);
    // A periodic log can drain the aggregate inside the next interval.
    m.scriptCost.ns+=100;
    CHECK(m.scriptCost.per(1)==0.001);
    m.scriptCost.ns+=500;
    m.firstDraw=301;m.lastDraw=410;m.drawThread=3;
    m.currentPipelines.firstUse=250;
    m.firstIndexed=120;
    m.indexThread=9;
    m.note_kernel("skip",999'999);
    m.note_kernel("Merge Textures",3'000'000);
    m.note_kernel("also skip",2'000'000);
    m.textureHashCost.ns=340;
    m.queues.stall(&QueueCosts::Snapshot::acquire,99'999);
    m.queues.stall(&QueueCosts::Snapshot::acquire,120'000);
    m.queues.stall(&QueueCosts::Snapshot::fence,330'000,50,8);
    m.queues.stall(&QueueCosts::Snapshot::semaphore,440'000);
    m.note_submit(50,260);m.note_submit(70,210);m.note_present(400);
    stats.decodeNs+=10;stats.waitNs+=20;
    m.computeReported.add(stats);
    stats={};
    stats.decodeNs=30;stats.imageWaitNs=40;stats.readbackNs=50;
    m.finish_frame(2,100,20'000'100,'P',true,1,310,&stats);
    const auto &s=window.slow[0];
    CHECK(window.measured==1 && window.over20==1 && window.focusedOver20==1 && !window.over50);
    CHECK(s.compute.decode==40 && s.compute.wait==20 && s.compute.imageWait==40 && s.compute.readback==50);
    m.computeReported.add(stats);
    CHECK(s.frame==2 && s.cycles==200 && s.script==600 && s.firstUse==250);
    CHECK(s.drawThread==3 && s.firstDraw==201 && s.lastDraw==310);
    CHECK(s.activity.window.thread==GetCurrentThreadId() && s.activity.io);
    CHECK(s.indexThread==9 && s.firstIndexed==20 && s.start==100);
    CHECK(s.kernelNs==3'000'000 && std::string_view(s.kernel.data())=="Merge_Textures");
    CHECK(s.driver.firstSubmit==210 && s.driver.longest.start==50 && s.driver.longest.thread==8);
    CHECK(std::string_view(s.driver.longest.kind)=="fence");
    CHECK(s.driver.submit.calls==2 && s.driver.submit.peak==70 && s.driver.submit.total==120);
    CHECK(s.driver.present.total==400 && m.slowestPipelines.frame==2);
    CHECK(s.texture==340 && s.driver.acquire.calls==1 && s.driver.acquire.peak==120'000);
    CHECK(s.driver.fence.peak==330'000 && s.driver.semaphore.peak==440'000);
    m.finish_frame(3,100,50'000'100,'D',false,2,700);
    CHECK(window.kept==2 && window.over50==1 && !s.cycles && !s.drawThread && !s.driver.submit.calls);
    CHECK(!s.kernelNs && !s.indexThread && !s.driver.longest.kind);
    CHECK(!s.compute.decode && !s.compute.imageWait && !s.compute.readback);
    for (unsigned i=4;i<=14;++i) {
        if (i==11) {
            m.firstDraw=m.lastDraw=90'000'100;
            m.drawThread=GetCurrentThreadId();
            m.queues.stall(&QueueCosts::Snapshot::acquire,25'000'000,2,7);
        }
        m.finish_frame(i,100,100+i*10'000'000,'P',true,1,i*100);
    }
    CHECK(window.lateScript==1 && window.noScript==10 && window.longWait==1 && window.lateScriptNs==90'000'000);
    CHECK(s.activity.render.thread==GetCurrentThreadId());
    CHECK(window.kept==6 && window.over20==13 && window.over50==11 && window.focusedOver20==12);
    CHECK(window.focusedOver50==10 && window.focusedSlowNs==950'000'000);
    CHECK(window.driver.acquire.calls==2 && window.driver.fence.calls==1 && !window.slow.front().texture);
    CHECK(window.slow.front().frame==14 && window.slow.back().frame==9);
    CHECK(window.driver.submit.calls==2 && window.driver.present.total==400);
    m.note_present(500);
    m.reset_frames();
    CHECK(!window.kept && !m.queues.take().present.calls);
    // Concurrent submit and present completions must stay coherent.
    std::jthread a([&]{for (int i=0;i<1000;++i) m.note_submit(3);});
    std::jthread b([&]{for (int i=0;i<1000;++i) m.note_present(5);});
    for (int i=0;i<50;++i) m.finish_frame(i,1,2,'P',true,1,0);
    a.join();b.join();
    m.finish_frame(51,1,2,'P',true,1,0);
    CHECK(window.driver.submit.total==3000 && window.driver.present.total==5000);
    CHECK(window.driver.submit.peak==3 && window.driver.present.peak==5);
    return 0;
}
