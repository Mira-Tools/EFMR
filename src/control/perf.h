#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Frame times and the cost of Mods for the panel and the control channel
// (docs/control.md). Numbers only, without Windows or Vulkan.
namespace ef::perf {
inline constexpr uint64_t second=1'000'000'000;

// Milliseconds per game frame, and the frame rate of the slowest 1%.
struct FrameStats {
    uint32_t frames{};
    double average{},median{},p99{},low1{};
    double fps() const {return average>0?1000/average:0;}
};
FrameStats frame_stats(std::vector<uint64_t> intervals);

// The game frames of the last ten seconds. Times are in nanoseconds.
class FrameWindow {
    struct Frame {uint64_t end,ns;};
    std::deque<Frame> frames;
    Frame slow{};
    double usual{};
public:
    static constexpr uint64_t span=10*second;
    // A frame this long is a hitch if it is also twice the usual one.
    static constexpr uint64_t hitchFloor=20'000'000;
    void add(uint64_t end,uint64_t ns);
    void clear() {*this={};}
    FrameStats stats() const;
    double seconds() const;
    struct Hitch {double ms{},ago{};}; // ago in seconds
    std::optional<Hitch> hitch(uint64_t now) const;
};

// Measures the same scene with the Mods and without them, and leaves them as
// they were. Whoever else shows or hides them meanwhile ends it and wins.
class Comparison {
public:
    enum State : uint8_t {Idle,Running,Done,Stopped};
    // Each half waits for the switch to settle before it counts frames.
    static constexpr uint64_t settle=second/2,measure=3*second;
    struct View {
        State state{};
        unsigned part{};    // 0 with Mods, 1 without
        double remaining{}; // seconds
        std::string_view reason;
        std::optional<FrameStats> shown,hidden;
    };
    // These return the visibility to set, nothing to leave it alone.
    std::optional<bool> start(bool hidden,uint32_t generation,uint64_t now);
    std::optional<bool> frame(bool hidden,bool focused,uint32_t generation,uint64_t now,uint64_t ns);
    std::optional<bool> stop(std::string_view reason);
    bool running() const {return state==Running;}
    View view(uint64_t now) const;
private:
    State state{};
    unsigned part{};
    bool before{};
    uint32_t scripts{};
    uint64_t begun{};
    std::string_view reason;
    std::vector<uint64_t> intervals;
    std::optional<FrameStats> results[2];
};

struct PackLoad {std::string path;double ms{},draws{};}; // per frame
struct Report {
    bool panel{},hidden{};
    double seconds{};
    FrameStats frames;
    std::optional<FrameWindow::Hitch> hitch;
    uint64_t used{},budget{},peak{}; // bytes of graphics memory
    // What the runtime spends on the render thread, and the packs by cost.
    double modMs{},modDraws{};
    std::vector<PackLoad> packs;
    Comparison::View compare;
};
struct Line {std::u16string text;bool warn{};};
// Six lines for the panel, a seventh while there is a comparison to show.
std::vector<Line> panel_lines(const Report &report,bool chinese);
}
