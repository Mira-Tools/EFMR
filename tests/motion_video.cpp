#include "motion/video.h"
#include "efmi/video_source.h"
#include "script/scripts.h"
#include "video_files.h"
#include <cmath>
#include <iostream>

using namespace ef::motion;
namespace fs=std::filesystem;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
const auto dir=fs::absolute("video-case");

int levels() {
    const PictureLevels l(8,2);
    CHECK(l.count==4 && l.levels[1].width==4 && l.levels[1].height==1 && l.levels[3].width==1 && l.levels[1].offset==64);
    std::vector<uint8_t> data(l.bytes);
    for (size_t i=0;i<64;++i) data[i]=uint8_t(i/4*8+i%4);
    l.reduce(data);
    // Two pixels of two rows each, by channel: 0, 8, 64 and 72.
    for (int c=0;c<4;++c) CHECK(std::abs(int(data[64+c])-(36+c))<=1 && std::abs(int(data[64+12+c])-(84+c))<=1);
    // The scalar path of an odd width gives the same mean.
    const PictureLevels odd(3,3);
    CHECK(odd.count==2 && odd.levels[1].width==1);
    std::vector<uint8_t> flat(odd.bytes,77);
    odd.reduce(flat);
    CHECK(flat[odd.levels[1].offset]==77);
    return 0;
}

int exact() {
    using namespace test_video;
    const auto path=dir/L"\u5f71\u7247.avi";
    write_avi(path);
    VideoDecoder decoder(path);
    CHECK(decoder.width()==width && decoder.height()==height && std::abs(decoder.seconds()-2)<.01);
    std::vector<uint8_t> out(width*height*4);
    const auto shows=[&](uint32_t picture) {
        decoder.copy(out);
        for (uint32_t y=0;y<height;++y) for (uint32_t x=0;x<width;++x) {
            uint8_t want[3];
            color(picture,x,y,want);
            const auto *is=out.data()+(y*width+x)*4;
            for (int c=0;c<3;++c) if (std::abs(is[c]-want[c])>1) return false;
            if (is[3]!=255) return false;
        }
        return true;
    };
    double at{};
    for (uint32_t i=0;i<count;++i) {
        CHECK(decoder.next(at) && std::abs(at-i/double(rate))<.002 && shows(i));
        CHECK(i+1<count?std::abs(decoder.following()-at-.1)<.002:std::isinf(decoder.following()));
    }
    CHECK(!decoder.next(at));
    // The last complete picture in front of a time.
    for (const auto &[time,picture]:std::initializer_list<std::pair<double,uint32_t>>{{1.25,12},{0,0},{.3,3},{5,19},{.95,9}}) {
        decoder.seek(time);
        CHECK(decoder.next(at) && std::abs(at-picture/double(rate))<.002 && shows(picture));
    }
    // Larger than a texture should be: the whole picture, reduced.
    write_avi(dir/"large.avi",4096,64,2);
    VideoDecoder large(dir/"large.avi");
    CHECK(large.width()==2048 && large.height()==32 && large.next(at) && large.next(at));
    out.assign(size_t(2048)*32*4,0);
    large.copy(out);
    CHECK(std::abs(out[0]-12)<=2 && std::abs(out[2]-200)<=4 && std::abs(out[size_t(2048)*31*4+2]-40)<=4);
    for (const auto &name:{"none.avi","text.mp4"}) {
        if (name[0]=='t') std::ofstream(dir/name)<<"not a video";
        bool refused{};
        try {VideoDecoder bad(dir/name);} catch (const std::runtime_error &) {refused=true;}
        CHECK(refused);
    }
    return 0;
}

int coded() {
    using namespace test_video;
    const auto path=dir/"coded.mp4";
    if (!write_mp4(path)) {std::cout<<"no H.264 encoder here, the coded file is left out\n";return 0;}
    VideoDecoder decoder(path);
    CHECK(decoder.width()==side && std::abs(decoder.seconds()-2)<.1);
    std::vector<uint8_t> out(side*side*4);
    const auto number=[&] {
        decoder.copy(out);
        return std::lround((out[(side/2*side+side/2)*4+1]-20)/3.);
    };
    double at{};
    for (uint32_t i=0;i<frames;++i) {
        CHECK(decoder.next(at));
        CHECK(std::abs(at-i/double(speed))<.005 && std::abs(number()-long(i))<=1);
    }
    // Between the key pictures, forwards and back.
    for (const double time:{1.5,.4,1.9,.1}) {
        decoder.seek(time);
        CHECK(decoder.next(at) && at<=time+.005 && at>time-.04 && std::abs(number()-std::lround(std::floor(time*speed+.01)))<=1);
    }
    return 0;
}

// The player, with a clock of the test's own. Waits for the decoder only.
struct Player {
    std::vector<std::vector<uint8_t>> memory=std::vector<std::vector<uint8_t>>(Video::slots);
    Video video;
    explicit Player(const fs::path &path):video(path,[this](size_t slot,size_t bytes) {
        memory[slot].resize(bytes);
        return std::span(memory[slot]);
    }) {}
    // The number of the picture that shows at a time, or -1 if none came.
    int at(double time,bool loop) {
        for (int i=0;i<400;++i) {
            video.want(time,loop);
            if (const auto p=video.take()) {
                shown=int(std::lround(memory[p->slot][0]/12.));
                video.release(p->slot);
                // Pictures count on over the laps, the clock may wrap.
                const double off=loop?std::remainder(p->at-time,2.):p->at-time;
                if (std::abs(off)<.099) return shown;
                continue;
            }
            Sleep(1);
        }
        return -1;
    }
    int shown=-1;
};

int playback() {
    const auto path=dir/"play.avi";
    test_video::write_avi(path);
    {
        Player p(path);
        CHECK(p.at(0,true)==0);
        const auto status=p.video.status();
        CHECK(std::abs(status.length-2)<.01 && status.levels.levels[0].width==test_video::width && status.problem.empty());
        for (int i=1;i<20;++i) CHECK(p.at(i*.1+.03,true)==i);
        // Over the end, for a time that counts on and for one that wraps.
        for (int i=20;i<45;++i) CHECK(p.at(i*.1+.03,true)==i%20);
        CHECK(p.video.status().seeks==0);
        for (int i=5;i<20;++i) CHECK(p.at(i*.1+.03,true)==i);
        // The first pictures of the next lap were ready before the wrap.
        for (int i=0;i<6;++i) CHECK(p.at(i*.1+.03,true)==i);
        CHECK(p.video.status().seeks==0);
        // Jumps, ahead and back.
        CHECK(p.at(1.45,true)==14 && p.at(.75,true)==7 && p.video.status().seeks==1);
        // The short way round leads over the end.
        CHECK(p.at(1.95,true)==19 && p.at(.35,true)==3);
    }
    {
        // Once: the last picture stays, and a step back starts again.
        Player p(path);
        CHECK(p.at(1.85,false)==18);
        CHECK(p.at(1.95,false)==19);
        for (int i=0;i<20;++i) {
            p.video.want(5,false);
            CHECK(!p.video.take());
            Sleep(1);
        }
        CHECK(p.at(.25,false)==2);
    }
    {
        // Nobody looks: after a moment the decoder rests.
        Player p(path);
        CHECK(p.at(0,true)==0);
        Sleep(400);
        const auto before=p.video.status();
        Sleep(300);
        const auto after=p.video.status();
        CHECK(before.decoded==after.decoded && !after.working && after.decoded<=1+Video::slots);
        // Pictures that came too late are dropped, not shown in a row.
        CHECK(p.at(.95,true)==9);
    }
    {
        Video broken(dir/"none.avi",[](size_t,size_t) {return std::span<uint8_t>{};});
        for (int i=0;i<500 && !broken.ended();++i) Sleep(2);
        CHECK(broken.ended() && !broken.status().problem.empty() && !broken.take());
        Video cramped(path,[](size_t,size_t) {return std::span<uint8_t>{};});
        for (int i=0;i<500 && !cramped.ended();++i) Sleep(2);
        CHECK(cramped.status().problem=="no memory for its pictures");
        // Ends without being waited for.
        Player p(path);
        p.video.finish();
        for (int i=0;i<500 && !p.video.ended();++i) Sleep(2);
        CHECK(p.video.ended() && p.video.status().problem.empty());
    }
    return 0;
}

int scripts() {
    using namespace ef;
    const auto mods=dir/"Mods",pack=mods/"Local";
    fs::create_directories(pack/"misc");
    fs::create_directories(mods/"Other");
    test_video::write_avi(pack/"clip.avi");
    Scripts vm;
    const auto load=[&](std::string_view data,std::string_view features="video") {
        std::ofstream(pack/"ef-vulkan.mod")<<"version=1\nrequires=base-textures,"<<features<<"\nentry=misc/look.ini\n";
        std::ofstream(pack/"misc/look.efvk")<<"namespace=Demo\n"<<data;
        vm.load(mods);
    };
    const std::string use="[TextureOverrideA]\nhash=11223344\nmatch_index_count=6\nhandling=skip\nmaterial.diffuse=ResourceClip\nmaterial=textures\ndrawindexed=6,0,0\n";
    load("[ResourceClip]\ntype=Video\nfilename=../clip.avi\n","glow");
    CHECK(vm.stats().fallbackPacks==1);
    // Only files of the package, and only settings that a video has.
    for (const auto bad:{"type=Video","type=Video\nfilename=../../Other/clip.avi","type=Video\nfilename=C:\\clip.avi","type=Video\nfilename=../clip.avi\nwidth=3",
             "type=Video\nfilename=../clip.avi\nformat=R8_UNORM","type=Video\nfilename=../clip.avi\ntime="}) {
        load(std::string("[ResourceClip]\n")+bad+"\n");
        CHECK(vm.stats().fallbackPacks==1);
    }
    load("[ResourceClip]\ntype=Video\nfilename=../clip.avi\nloop=window_width\ntime=window_height/10\n"+use);
    CHECK(!vm.stats().fallbackPacks && vm.stats().features.video);
    const auto show=[&] {
        Input in{0x11223344,6};
        in.outputs=3;in.pixelViews=4;in.materials={0,-1,-1};
        auto out=vm.execute(in);
        return out.draws.empty()?View{}:out.draws[0].slots.get(DrawSlots::PixelViews,0);
    };
    vm.present({.time=1,.width=1,.height=4});
    const auto first=show();
    CHECK(first.data && first.data->video && first.data->image && first.data->file.empty());
    const auto source=first.data->video;
    CHECK(source->file.filename()=="clip.avi" && source->loop && std::abs(source->time.value_or(0)-.4)<1e-6);
    vm.present({.time=2,.width=0,.height=15});
    // The same file behind every draw, at the values of the frame.
    CHECK(show().data->video==source && !source->loop && std::abs(source->time.value_or(0)-1.5)<1e-6);
    load("[ResourceClip]\ntype=Video\nfilename=../clip.avi\nloop=off\n"+use);
    vm.present({.time=3});
    CHECK(!show().data->video->time && !show().data->video->loop);
    return 0;
}
}

int main() {
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    fs::create_directories(dir);
    for (const auto test:{levels,exact,coded,playback,scripts}) if (const auto line=test()) return line;
    std::cout<<"Videos: levels, exact and coded files, playback and scripts\n";
    return 0;
}
