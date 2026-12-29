#pragma once
#include <algorithm>
#include <atomic>
#include <future>
#include <thread>
#include <vector>

namespace ef::script {
// Only independent work uses this queue. All workers finish, including
// on exceptions, before the caller publishes the ordered results.
template<class Task> void parallel_for(size_t count,const Task &run) {
    const auto threads=std::min<size_t>({count,4,std::thread::hardware_concurrency()/2});
    if (threads<2) {
        for (size_t i=0;i<count;++i) run(i);
        return;
    }
    std::atomic_size_t next{};
    auto work=[&] {
        for (;;) {
            const auto i=next.fetch_add(1,std::memory_order_relaxed);
            if (i>=count) return;
            run(i);
        }
    };
    std::vector<std::future<void>> jobs;
    for (size_t i=1;i<threads;++i) jobs.push_back(std::async(std::launch::async|std::launch::deferred,work));
    work();
    for (auto &job:jobs) job.get();
}
} // namespace ef::script
