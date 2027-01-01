#include "motion/sound.h"
#include "script/sound.h"
#include <windows.h>
#include <objbase.h>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace ef::motion;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
constexpr size_t rate=48000;
std::shared_ptr<const Clip> tone(double seconds,int16_t left=16384,int16_t right=16384) {
    auto c=std::make_shared<Clip>();
    for (size_t i=0;i<size_t(seconds*rate);++i) {c->samples.push_back(left);c->samples.push_back(right);}
    return c;
}
std::vector<float> take(Mixer &m,double seconds) {
    std::vector<float> out(size_t(seconds*rate)*2);
    m.mix(out);
    return out;
}
bool same(float a,float b,float e=1e-3f) {return std::abs(a-b)<e;}
}

// Mixing and decoding only. Nothing here opens an output device.
int main() {
    Mixer m;
    CHECK(m.idle() && take(m,.01)[0]==0);
    Cue cue{1};
    cue.volume=.5f;
    m.start(cue,tone(.1));
    auto out=take(m,.05);
    CHECK(same(out[0],.25f) && same(out.back(),.25f) && m.playing()==1);
    out=take(m,.1);
    CHECK(same(out[size_t(.04*rate)*2],.25f) && out.back()==0 && m.idle());

    // Buses, both channels, and the pitch as a speed.
    m.levels({.5f,1,1});
    cue.volume=1;
    m.start(cue,tone(.1,8192,-8192));
    out=take(m,.01);
    CHECK(same(out[0],.125f) && same(out[1],-.125f));
    m.levels({1,1,1});
    m.stop();
    take(m,.2);
    cue.pitch=2;
    m.start(cue,tone(.1));
    out=take(m,.1);
    CHECK(same(out[size_t(.045*rate)*2],.5f) && out[size_t(.055*rate)*2]==0);

    // A loop fades in, goes on, and fades out when told.
    Cue loop{2};
    loop.loop=true;
    loop.fade=.1f;
    m.start(loop,tone(.05));
    out=take(m,1);
    CHECK(out[0]<.01f && same(out[size_t(.05*rate)*2],.25f,.01f) && same(out.back(),.5f));
    m.stop(2);
    CHECK(m.playing()==0 && !m.idle());
    out=take(m,.2);
    CHECK(same(out[size_t(.05*rate)*2],.25f,.01f) && out.back()==0 && m.idle());

    // One more than fits ends the oldest, without a click.
    for (uint32_t i=0;i<Mixer::most+1;++i) {
        Cue one{100+i};
        one.volume=i?1/64.f:1.f;
        m.start(one,tone(1));
    }
    CHECK(m.playing()==Mixer::most);
    out=take(m,.05);
    CHECK(out[0]>.6f && same(out.back(),.5f*float(Mixer::most)/64,.002f));
    float jump=0;
    for (size_t i=2;i<out.size();i+=2) jump=std::max(jump,std::abs(out[i]-out[i-2]));
    CHECK(jump<.01f);
    m.stop();
    take(m,.2);
    CHECK(m.idle());

    // A voice lowers music while it plays and nothing else.
    Cue music{3},voice{4},effect{5};
    music.bus=2;music.loop=true;music.fade=0;
    voice.bus=1;voice.duck=true;voice.volume=0;
    m.start(music,tone(1));
    CHECK(same(take(m,.1).back(),.5f) && m.duck()==1);
    m.start(voice,tone(.5));
    out=take(m,.3);
    CHECK(same(out.back(),.5f*.35f) && same(m.duck(),.35f));
    m.start(effect,tone(.1));
    CHECK(same(take(m,.01).back(),.5f*.35f+.5f));
    for (int n=0;n<150;++n) out=take(m,.01);
    CHECK(same(out.back(),.5f) && m.duck()==1);
    // Moving gains glide.
    m.place(3,0,1);
    out=take(m,.1);
    CHECK(out[0]>.45f && same(out[out.size()-2],0) && same(out.back(),.5f));
    m.stop();
    take(m,1);

    // Where a sound comes from.
    CHECK(same(hear({0,0,1},1,20).left,1) && same(hear({0,0,1},1,20).right,1));
    const auto right=hear({5,0,0},1,20),behind=hear({0,0,-5},1,20);
    CHECK(right.left<.01f && right.right>.8f && same(behind.left,behind.right));
    CHECK(hear({0,0,25},1,20).left==0 && hear({0,0,10},1,20).left<hear({0,0,5},1,20).left);
    CHECK(same(hear({.1f,0,0},1,20).left,1,.1f) && hear({NAN,0,0},1,20).left==0);

    // Files.
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    namespace fs=std::filesystem;
    const auto dir=fs::absolute("sound-case");
    fs::create_directories(dir);
    const auto wave=[&](const wchar_t *name,double seconds) {
        std::ofstream file(dir/name,std::ios::binary);
        const uint32_t frames=uint32_t(seconds*22050),bytes=frames*2;
        const auto put=[&](auto v) {file.write(reinterpret_cast<const char *>(&v),sizeof v);};
        file.write("RIFF",4);put(uint32_t(36+bytes));file.write("WAVEfmt ",8);
        put(uint32_t(16));put(uint16_t(1));put(uint16_t(1));put(uint32_t(22050));put(uint32_t(44100));put(uint16_t(2));put(uint16_t(16));
        file.write("data",4);put(bytes);
        for (uint32_t i=0;i<frames;++i) put(int16_t(8192));
        return dir/name;
    };
    const auto path=wave(L"\u58f0.wav",.5);
    const auto clip=load_clip(path);
    const auto middle=clip->samples.size()/4*2;
    CHECK(std::abs(double(clip->samples.size())/2/rate-.5)<.02 && std::abs(clip->samples[middle]-8192)<64);
    for (const auto &bad:{wave(L"long.wav",10.5),dir/"none.wav"}) {
        bool refused{};
        try {load_clip(bad);} catch (const std::runtime_error &) {refused=true;}
        CHECK(refused);
    }
    {
        // Reading ahead needs no player thread.
        Sounds sounds;
        sounds.preload({path,dir/"none.wav"});
        Sounds::Report r;
        for (int n=0;n<200 && !(r.bytes && r.failed);++n) {
            Sleep(10);
            r=sounds.report();
        }
        CHECK(r.bytes==clip->samples.size()*2 && r.failed==1 && !r.thread && sounds.duck()==1);
    }

    // Starts of a declared sound.
    ef::ScriptSound rule;
    rule.files={"a","b","c"};
    rule.cooldown=1;
    ef::SoundTurn turn;
    uint32_t chance=12345,last=UINT32_MAX;
    const auto next=[&] {return chance=chance*1664525u+1013904223u;};
    CHECK(turn.take(rule,0,next()) && !turn.take(rule,.5,next()));
    turn={};
    for (int n=0;n<100;++n) {
        const auto c=turn.take(rule,n,next());
        CHECK(c && c->file<3 && c->file!=last && c->pitch==1);
        last=c->file;
    }
    rule.pick=ef::ScriptSound::InOrder;
    rule.pitch={.5f,1.5f};
    turn={};
    float low=2,high=0;
    for (uint32_t n=0;n<100;++n) {
        const auto c=turn.take(rule,n,next());
        CHECK(c && c->file==n%3);
        low=std::min(low,c->pitch);
        high=std::max(high,c->pitch);
    }
    CHECK(low>=.5f && low<.7f && high<=1.5f && high>1.3f);
    std::cout<<"motion sound checks passed\n";
}
