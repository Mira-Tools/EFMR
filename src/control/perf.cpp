#include "perf.h"
#include <algorithm>
#include <cstdio>
#include <windows.h>

namespace ef::perf {
FrameStats frame_stats(std::vector<uint64_t> intervals) {
    FrameStats out;
    if (intervals.empty()) return out;
    std::sort(intervals.begin(),intervals.end());
    uint64_t total=0,slow=0;
    for (auto ns:intervals) total+=ns;
    // The same definitions as the ten-second log lines.
    const auto n=intervals.size(),worst=(n+99)/100;
    for (size_t i=0;i<worst;++i) slow+=intervals[n-1-i];
    const auto at=[&](size_t percent) {return double(intervals[(n*percent-1)/100])/1e6;};
    out.frames=uint32_t(n);
    out.average=double(total)/double(n)/1e6;
    out.median=at(50);
    out.p99=at(99);
    out.low1=slow?1e9*double(worst)/double(slow):0;
    return out;
}

void FrameWindow::add(uint64_t end,uint64_t ns) {
    if (!ns) return;
    if (usual>0 && ns>=hitchFloor && double(ns)>=2*usual) slow={end,ns};
    else usual=usual>0?usual+.05*(double(ns)-usual):double(ns);
    frames.push_back({end,ns});
    while (!frames.empty() && end-frames.front().end>span) frames.pop_front();
}

FrameStats FrameWindow::stats() const {
    std::vector<uint64_t> intervals;
    intervals.reserve(frames.size());
    for (const auto &f:frames) intervals.push_back(f.ns);
    return frame_stats(std::move(intervals));
}

double FrameWindow::seconds() const {
    uint64_t total=0;
    for (const auto &f:frames) total+=f.ns;
    return double(total)/second;
}

std::optional<FrameWindow::Hitch> FrameWindow::hitch(uint64_t now) const {
    if (!slow.ns) return {};
    return Hitch{double(slow.ns)/1e6,now>slow.end?double(now-slow.end)/second:0};
}

std::optional<bool> Comparison::start(bool hidden,uint32_t generation,uint64_t now) {
    if (running()) return {};
    *this={};
    state=Running;
    before=hidden;
    scripts=generation;
    begun=now;
    return false;
}

std::optional<bool> Comparison::stop(std::string_view why) {
    if (!running()) return {};
    state=Stopped;
    reason=why;
    intervals.clear();
    return before;
}

std::optional<bool> Comparison::frame(bool hidden,bool focused,uint32_t generation,uint64_t now,uint64_t ns) {
    if (!running()) return {};
    if (generation!=scripts || hidden!=(part==1)) {
        // The new state is someone's choice, so nothing is put back.
        stop(generation!=scripts?"reload":"switched");
        return {};
    }
    // In the background the game draws at another rate.
    if (!focused) return stop("unfocused");
    const auto passed=now-begun;
    // The frame that ends within the pause may have begun before the switch.
    if (passed>settle && ns<=passed-settle) intervals.push_back(ns);
    if (passed<settle+measure) return {};
    results[part]=frame_stats(std::move(intervals));
    intervals.clear();
    begun=now;
    if (!part++) return true;
    part=1;
    state=Done;
    return before;
}

Comparison::View Comparison::view(uint64_t now) const {
    View out{state,part,0,reason,results[0],results[1]};
    if (running()) {
        const auto left=begun+settle+measure;
        out.remaining=(now<left?double(left-now):0)/second+(part?0:double(settle+measure)/second);
    }
    return out;
}

namespace {
std::u16string wide(std::string_view text) {
    const int n=MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),nullptr,0);
    std::u16string out(size_t(std::max(n,0)),u'\0');
    if (n>0) MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),reinterpret_cast<wchar_t *>(out.data()),n);
    return out;
}
template<class... A> std::u16string format(const char *pattern,A... values) {
    char text[256];
    std::snprintf(text,sizeof text,pattern,values...);
    return wide(text);
}
// The folder's own name, short enough for the panel.
std::u16string title(const std::string &path) {
    constexpr size_t limit=16;
    auto name=wide(std::string_view(path).substr(path.find_last_of("\\/")+1));
    if (name.size()>limit) {
        name.resize(limit-1);
        name+=u'~';
    }
    return name;
}
}

std::vector<Line> panel_lines(const Report &r,bool zh) {
    std::vector<Line> out;
    const auto &f=r.frames;
    out.push_back({format(zh?"帧 %.1f ms  %.0f 帧/秒  1%% 低帧 %.0f":"Frame %.1f ms  %.0f fps  1%% low %.0f",f.median,f.fps(),f.low1)});
    if (r.hitch) out.push_back({format(zh?"最近卡顿 %.0f ms  %.0f 秒前":"Last hitch %.0f ms  %.0f s ago",r.hitch->ms,r.hitch->ago),r.hitch->ago<3});
    else out.push_back({wide(zh?"没有卡顿":"No hitch")});
    constexpr double GiB=1024.0*1024*1024;
    out.push_back({format(zh?"显存 %.1f / %.1f GB  Mod %.2f ms":"VRAM %.1f / %.1f GB  Mods %.2f ms",
                          double(r.used)/GiB,double(r.budget)/GiB,r.modMs),r.budget && r.used>r.budget-r.budget/20});
    for (size_t i=0;i<3;++i) {
        auto &line=out.emplace_back();
        if (r.hidden) {
            if (!i) line.text=wide(zh?"Mod 已隐藏":"Mods hidden");
        } else if (i<r.packs.size()) line.text=title(r.packs[i].path)+format("  %.2f ms",r.packs[i].ms);
    }
    const auto &c=r.compare;
    if (c.state==Comparison::Running)
        out.push_back({format(zh?"对比 %u/2  剩 %.0f 秒":"Comparing %u/2  %.0f s left",c.part+1,c.remaining)});
    else if (c.state==Comparison::Done)
        out.push_back({format(zh?"有 Mod %.1f ms / %.0f  原版 %.1f ms / %.0f":"Mods %.1f ms / %.0f  Game %.1f ms / %.0f",
                              c.shown->median,c.shown->low1,c.hidden->median,c.hidden->low1)});
    else if (c.state==Comparison::Stopped) out.push_back({wide(zh?"对比中断":"Comparison stopped")});
    return out;
}
}
