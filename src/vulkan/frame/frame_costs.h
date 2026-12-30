#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <mutex>
#include <utility>

namespace ef::vk {
// Completions can arrive on several threads, including between two game
// frames. Move the count, total and peak together without taking rt->guard.
struct QueueCosts {
    struct Calls {
        uint64_t calls{},total{},peak{};
        void add(uint64_t ns) {
            ++calls;
            total+=ns;
            peak=std::max(peak,ns);
        }
        void merge(const Calls &other) {
            calls+=other.calls;
            total+=other.total;
            peak=std::max(peak,other.peak);
        }
    };
    struct Span {
        uint64_t start{},ns{};
        uint32_t thread{};
        const char *kind{};
        void note(const char *operation,uint64_t begin,uint64_t duration,uint32_t id) {
            if (duration>ns && begin && id) *this={begin,duration,id,operation};
        }
    };
    struct Snapshot {
        Calls submit,present,acquire,fence,semaphore;
        Span longest;
        uint64_t firstSubmit{};
    };
    void submit(uint64_t ns,uint64_t start=0,uint32_t thread=0) {
        std::lock_guard lock(mutex);
        current.submit.add(ns);
        if (!current.firstSubmit || (start && start<current.firstSubmit)) current.firstSubmit=start;
        current.longest.note("submit",start,ns,thread);
    }
    void present(uint64_t ns,uint64_t start=0,uint32_t thread=0) {
        std::lock_guard lock(mutex);
        current.present.add(ns);
        current.longest.note("present",start,ns,thread);
    }
    void stall(Calls Snapshot::*kind,uint64_t ns,uint64_t start=0,uint32_t thread=0) {
        // Keep short waits off the shared counter lock.
        if (ns<100'000) return;
        std::lock_guard lock(mutex);
        (current.*kind).add(ns);
        current.longest.note(kind==&Snapshot::acquire?"acquire":kind==&Snapshot::fence?"fence":"semaphore",
                             start,ns,thread);
    }
    Snapshot take() {
        std::lock_guard lock(mutex);
        return std::exchange(current,{});
    }
private:
    std::mutex mutex;
    Snapshot current;
};

struct FrameActivity {
    struct Cpu {
        uint32_t thread{};
        uint64_t ns{},cycles{};
    } window,render;
    uint64_t readBytes{},writtenBytes{};
    bool io{};
};

struct FrameSample {
    uint32_t frame{},thread{},drawThread{};
    char boundary{};
    bool focused{};
    uint64_t elapsed{},cycles{},firstDraw{},lastDraw{};
    QueueCosts::Snapshot driver;
    FrameActivity activity;
    uint64_t start{},firstIndexed{},kernelNs{};
    uint32_t indexThread{};
    std::array<char,64> kernel{};
    uint64_t hash{},prepare{},script{},binding{},shader{},ui{},input{},vm{},menu{},menuWait{},menuSubmit{};
    uint64_t lock{},pipeline{},firstUse{},warmWait{},maintenance{},report{},texture{};
};

struct FrameSamples {
    QueueCosts::Snapshot driver;
    uint32_t measured{},focused{},over20{},over50{},focusedOver20{},focusedOver50{},kept{};
    uint64_t focusedSlowNs{},lateScriptNs{};
    uint32_t lateScript{},noScript{},longWait{};
    // Bound the text and disk traffic even when a game limits background
    // rendering to a few FPS. Keep the worst intervals, not the first six.
    std::array<FrameSample,6> slow{};
    void add(const FrameSample &s) {
        driver.submit.merge(s.driver.submit);
        driver.present.merge(s.driver.present);
        driver.acquire.merge(s.driver.acquire);
        driver.fence.merge(s.driver.fence);
        driver.semaphore.merge(s.driver.semaphore);
        if (!s.elapsed) return;
        ++measured;
        focused+=s.focused;
        if (s.elapsed<20'000'000) return;
        ++over20;
        focusedOver20+=s.focused;
        if (s.elapsed>=50'000'000) {
            ++over50;
            if (!s.drawThread) ++noScript;
            else if (s.firstDraw>=s.elapsed-s.elapsed/4) {
                ++lateScript;
                lateScriptNs+=s.firstDraw;
            }
            if (s.driver.longest.ns>=20'000'000) ++longWait;
            if (s.focused) {
                ++focusedOver50;
                focusedSlowNs+=s.elapsed;
            }
        }
        if (kept==slow.size() && slow.back().elapsed>=s.elapsed) return;
        if (kept<slow.size()) ++kept;
        auto i=kept-1;
        while (i && slow[i-1].elapsed<s.elapsed) {
            slow[i]=slow[i-1];
            --i;
        }
        slow[i]=s;
    }
};
} // namespace ef::vk
