#pragma once
#include "control/perf.h"
#include "script/scripts.h"
#include <chrono>
#include <deque>
#include <iosfwd>

namespace ef::vk {
// The performance panel and what it shows (docs/control.md). Render thread
// only, under rt->guard. Nothing is sampled, timed or drawn until the panel
// is on, a tool asks or a comparison runs: then active() is false.
class PerfMonitor {
public:
    bool active() const {return running;}
    bool shown() const {return panel;}
    // Each load. The key gives way to scripts and the other shortcuts.
    void configure(const Scripts &scripts,std::ostream &log);
    bool enabled() const {return !key.empty();}
    void sample(const Frame &input,std::ostream &log);
    void show(bool on,std::ostream &log);
    // A new device starts without the panel. Before the old one goes away.
    void close();
    // At the end of each game frame, while active.
    void frame(uint64_t now,uint64_t ns);
    // What a tool gets. Keeps measuring for some seconds.
    const perf::Report &ask(uint64_t now);
    bool compare(uint64_t now);
    void cancel();
    // The cost of replacing draws goes to the pack that issued them.
    struct Binding {
        uint64_t *ns{};
        std::chrono::steady_clock::time_point start;
        ~Binding() {if (ns) *ns+=uint64_t((std::chrono::steady_clock::now()-start).count());}
    };
    Binding binding(u32 pack) {
        if (!running || pack>=bindings.size()) return {};
        return {&bindings[pack],std::chrono::steady_clock::now()};
    }
    // The script items of this frame, unless hidden, and the panel on top.
    void compose(const std::vector<OverlayItem> *items);
    const std::vector<OverlayItem> &overlay() const {return composed;}
private:
    struct Totals {
        uint64_t at{},mods{};
        u32 frame{};
        std::vector<PackCost> packs;
    };
    // The characters in use, drawn by Windows into the cells of a menu font.
    struct Font {
        std::u16string characters;
        std::array<unsigned char,95> widths{};
        int size{},width{},height{};
        View image;
        bool failed{};
        bool draw(const std::u16string &wanted,int pixels);
    };
    bool running{},panel{},chinese{},held{};
    std::string key;
    uint64_t lease{},refreshed{};
    u32 generation{};
    perf::FrameWindow frames;
    perf::Comparison comparison;
    perf::Report last;
    std::deque<Totals> totals;
    std::vector<uint64_t> bindings;
    Font font;
    std::vector<OverlayItem> lines,composed;
    void wake();
    void rest();
    void refresh(uint64_t now);
    void draw_lines();
    void hide_mods(std::optional<bool> hidden);
};
// What the window shows this frame, empty while the interface is hidden.
const std::vector<OverlayItem> &window_overlay();
}
