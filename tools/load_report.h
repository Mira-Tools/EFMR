#pragma once
#include "script/setup.h"
#include <chrono>
#include <iostream>
#include <windows.h>
#include <psapi.h>

namespace ef::audit {
// No Vulkan device, draw submission, UI or persistence target. Measure
// process memory separately from driver heaps and texture allocations.
inline int load_report(const std::filesystem::path &mods) {
    using Clock=std::chrono::steady_clock;
    auto snapshot=[] {
        PROCESS_MEMORY_COUNTERS_EX usage{};
        usage.cb=sizeof(usage);
        GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&usage),sizeof(usage));
        return usage;
    };
    auto initial=snapshot();
    Scripts scripts;
    const auto start=Clock::now();
    ScriptSetup compiled(mods);
    const auto ready=Clock::now();
    compiled.activate(scripts);
    const auto finish=Clock::now();
    const auto loaded=snapshot();
    auto ms=[](auto d){return std::chrono::duration<double,std::milli>(d).count();};
    const auto &s=scripts.stats();
    std::cout<<"Scripts files="<<s.files<<" native="<<s.nativeEntries<<" commands="<<s.actions
             <<" selectors="<<s.selectors<<" projections="<<s.projectionPasses
             <<" legacyVertexFilters="<<s.legacyVertexFilters<<" invalid="<<s.invalid<<" fallback="<<s.fallbackPacks
             <<" unprovided="<<s.unprovided<<" missingReferences="<<s.missingReferences
             <<" repeatedSections="<<s.repeatedSections<<" reorderedOverrides="<<s.reorderedOverrides<<" compileMs="<<ms(ready-start)
             <<" activateMs="<<ms(finish-ready)<<" totalMs="<<ms(finish-start)<<'\n';
    if (loaded.cb && loaded.PeakPagefileUsage)
        std::cout<<"Process startPrivateBytes="<<initial.PrivateUsage<<" privateBytes="<<loaded.PrivateUsage
                 <<" peakCommitBytes="<<loaded.PeakPagefileUsage<<" workingSetBytes="<<loaded.WorkingSetSize
                 <<" peakWorkingSetBytes="<<loaded.PeakWorkingSetSize<<'\n';
    return s.invalid || s.fallbackPacks || s.errors?5:0;
}
} // namespace ef::audit
