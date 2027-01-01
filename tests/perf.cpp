#include "control/perf.h"
#include "control/protocol.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace ef;
using namespace ef::perf;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
constexpr uint64_t ms=1'000'000;
bool near(double a,double b) {return std::abs(a-b)<1e-6;}

int window() {
    CHECK(!frame_stats({}).frames && !frame_stats({}).fps());
    std::vector<uint64_t> frames(200,10*ms);
    frames[7]=40*ms;
    frames[9]=60*ms;
    const auto s=frame_stats(frames);
    CHECK(s.frames==200 && near(s.median,10) && near(s.p99,10) && near(s.average,10.4) && near(s.low1,20));
    FrameWindow w;
    uint64_t now=second;
    auto run=[&](unsigned n,uint64_t ns) {while (n--) w.add(now+=ns,ns);};
    w.add(now,0);
    CHECK(!w.stats().frames && !w.hitch(now));
    run(100,10*ms);
    CHECK(w.stats().frames==100 && near(w.seconds(),1) && !w.hitch(now));
    // Twice the usual time and 20 ms: 15 ms is neither, 25 ms is both.
    run(1,15*ms);
    CHECK(!w.hitch(now));
    run(1,25*ms);
    run(50,10*ms);
    CHECK(w.hitch(now) && near(w.hitch(now)->ms,25) && near(w.hitch(now)->ago,.5));
    // A scene that runs at 30 ms is slow, but each frame is no hitch.
    FrameWindow slow;
    for (int i=0;i<300;++i) slow.add(now+=30*ms,30*ms);
    CHECK(!slow.hitch(now));
    // Ten seconds stay.
    run(3000,10*ms);
    CHECK(w.stats().frames<=1001 && w.stats().frames>=1000 && near(w.hitch(now)->ms,25));
    return 0;
}

int comparison() {
    // A game loop whose Mods cost 2 ms.
    struct Game {
        Comparison c;
        bool hidden{},focused=true;
        uint32_t scripts=3;
        uint64_t now=second;
        unsigned switches{};
        void set(std::optional<bool> to) {if (to && *to!=hidden) {hidden=*to;++switches;}}
        void frame() {
            const uint64_t ns=(hidden?8:10)*ms;
            now+=ns;
            set(c.frame(hidden,focused,scripts,now,ns));
        }
        void start() {set(c.start(hidden,scripts,now));}
        unsigned finish() {unsigned n=0;while (c.running() && n<5000) {frame();++n;}return n;}
    };
    using State=Comparison::State;
    for (const bool before:{false,true}) {
        Game g;
        g.hidden=before;
        g.start();
        CHECK(g.c.running() && !g.hidden && near(g.c.view(g.now).remaining,7));
        // A second request joins the first.
        g.start();
        g.finish();
        const auto v=g.c.view(g.now);
        CHECK(v.state==State::Done && g.hidden==before && near(v.shown->median,10) && near(v.hidden->median,8));
        CHECK(v.shown->frames>=299 && v.shown->frames<=301 && v.hidden->frames>=374 && v.hidden->frames<=376 && !v.remaining);
        CHECK(near(v.shown->low1,100) && near(v.hidden->low1,125));
    }
    // Whoever switches meanwhile keeps the result. Everything else restores.
    for (const unsigned frames:{20u,400u}) {
        Game g;
        g.start();
        for (unsigned i=0;i<frames;++i) g.frame();
        CHECK(g.hidden==(frames==400));
        g.hidden=!g.hidden;
        const bool chosen=g.hidden;
        g.frame();
        CHECK(!g.c.running() && g.c.view(g.now).reason=="switched" && g.hidden==chosen);
    }
    {
        Game g;
        g.start();
        for (int i=0;i<400;++i) g.frame();
        CHECK(g.hidden);
        g.focused=false;
        g.frame();
        CHECK(!g.hidden && g.c.view(g.now).state==State::Stopped && g.c.view(g.now).reason=="unfocused");
        g.focused=true;
        g.start();
        for (int i=0;i<400;++i) g.frame();
        g.set(g.c.stop("cancelled"));
        CHECK(!g.hidden && g.c.view(g.now).reason=="cancelled" && !g.c.stop("again"));
        g.hidden=true;
        g.start();
        for (int i=0;i<40;++i) g.frame();
        // A reload shows the Mods by itself.
        ++g.scripts;
        g.frame();
        CHECK(!g.hidden && g.c.view(g.now).reason=="reload" && !g.c.view(g.now).shown);
    }
    return 0;
}

int output() {
    Report r;
    r.seconds=10;
    r.frames={1180,8.4,8.3,12,88};
    r.hitch=FrameWindow::Hitch{45.2,2};
    r.used=uint64_t(9.8*1024*1024*1024);
    r.budget=uint64_t(14.9*1024*1024*1024);
    r.modMs=1.236;
    r.packs={{"Mods\\Role\\\xe9\x95\xbf\xe8\xa3\x99",.41,42},{"Mods\\A name that is far too long",.3,2}};
    auto lines=panel_lines(r,true);
    CHECK(lines.size()==6 && lines[0].text==u"帧 8.3 ms  119 帧/秒  1% 低帧 88" && !lines[0].warn);
    CHECK(lines[1].text==u"最近卡顿 45 ms  2 秒前" && lines[1].warn && lines[2].text==u"显存 9.8 / 14.9 GB  Mod 1.24 ms" && !lines[2].warn);
    CHECK(lines[3].text==u"长裙  0.41 ms" && lines[4].text==u"A name that is ~  0.30 ms" && lines[5].text.empty());
    r.hitch.reset();
    r.hidden=true;
    r.used=r.budget;
    r.compare={Comparison::Running,1,2.4};
    lines=panel_lines(r,false);
    CHECK(lines.size()==7 && lines[0].text==u"Frame 8.3 ms  119 fps  1% low 88" && lines[1].text==u"No hitch" && lines[2].warn);
    CHECK(lines[3].text==u"Mods hidden" && lines[4].text.empty() && lines[6].text==u"Comparing 2/2  2 s left");
    for (const auto &line:lines) CHECK(line.text.size()<=64);
    r.compare={Comparison::Done,1,0,{},FrameStats{300,10,10,11,90},FrameStats{375,8,8,9,120}};
    CHECK(panel_lines(r,true)[6].text==u"有 Mod 10.0 ms / 90  原版 8.0 ms / 120");

    const auto reply=control::perf_reply("p",r);
    auto has=[&](std::string_view text) {return reply.find(text)!=reply.npos;};
    CHECK(reply.starts_with("{\"protocol\":1,\"id\":\"p\",\"ok\":true,\"panel\":false,\"hidden\":true,\"seconds\":10.00,\"frames\":1180,"
                            "\"average\":8.400,\"median\":8.300,\"p99\":12.000,\"fps\":119.0,\"low1\":88.0,\"hitch\":null,\"memory\":{\"usage\":"));
    CHECK(has("\"mods\":{\"ms\":1.236,\"draws\":0.0},\"packs\":[{\"path\":\"Mods\\\\Role\\\\\xe9\x95\xbf\xe8\xa3\x99\",\"ms\":0.410,\"draws\":42.0},"));
    CHECK(has("\"compare\":{\"state\":\"done\",\"part\":null,\"remaining\":0.0,\"reason\":null,\"shown\":{\"frames\":300,") &&
          reply.ends_with("\"fps\":125.0,\"low1\":120.0}}}"));
    using namespace control;
    CHECK(parse("efmr/1 p perf").request.perf==PerfPart::Report && command_name(Command::Perf)=="perf");
    CHECK(parse("efmr/1 p perf show").request.alternate && !parse("efmr/1 p perf hide").request.alternate);
    CHECK(parse("efmr/1 p perf compare").request.perf==PerfPart::Compare && parse("efmr/1 p perf cancel").request.perf==PerfPart::Cancel);
    for (const auto *bad:{"on","compare now","show 1"}) CHECK(parse(std::string("efmr/1 p perf ")+bad).error==Error::Malformed);
    return 0;
}

// The time and the draws go to the folder that declares the list.
int costs() {
    const auto root=fs::absolute("perf-case"),mods=root/"Mods";
    fs::create_directories(mods/"A");
    fs::create_directories(mods/"B");
    std::ofstream(mods/"A"/"a.ini")<<"[TextureOverrideA]\nhash=12345678\nhandling=skip\ndrawindexed=3,0,0\ndrawindexed=3,3,0\n";
    std::ofstream(mods/"B"/"b.ini")<<"[Present]\n$x=$x+1\n";
    Scripts vm;
    vm.load(mods);
    const Input draw{0x12345678,3};
    CHECK(vm.packs().size()==2 && !vm.measured() && vm.execute(draw).pack==Pack::none && vm.pack_costs().empty());
    vm.measure(true);
    const auto result=vm.execute(draw);
    vm.present(Frame{1});
    const auto costs=vm.pack_costs();
    const size_t a=vm.packs()[0].path=="Mods\\A"?0:1;
    CHECK(result.pack==a && result.draws.size()==2 && costs.size()==2 && costs[a].draws==2 && costs[a].ns);
    CHECK(!costs[1-a].draws && costs[1-a].ns);
    vm.measure(false);
    const auto before=costs[a].ns;
    vm.execute(draw);
    CHECK(vm.pack_costs()[a].ns==before);
    std::error_code ec;
    fs::remove_all(root,ec);
    return 0;
}
}

int main() {
    if (const int line=window()) return line;
    if (const int line=comparison()) return line;
    if (const int line=output()) return line;
    return costs();
}
