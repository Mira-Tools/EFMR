#include "sound.h"
#include "audio_output.h"
#include "music.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace ef::motion {
namespace {
constexpr uint32_t rate=AudioOutput::rate,channels=AudioOutput::channels;
constexpr float quiet=.35f;                    // of music below a voice
constexpr float duckSeconds[2]{.12f,.5f};      // down and up again
constexpr float cutSeconds=.005f;              // short enough to be a cut, without a click
constexpr float glideSeconds=.03f;             // of gains that move
constexpr double aheadSeconds=.045;            // what the device holds
constexpr size_t cacheBytes=size_t(48)<<20,aheadBytes=cacheBytes/2;
constexpr auto idleTime=std::chrono::seconds(3);

float approach(float now,float to,float step) {return now<to?std::min(to,now+step):std::max(to,now-step);}
std::string name_of(const std::filesystem::path &path) {
    const auto name=path.filename().u8string();
    return {reinterpret_cast<const char *>(name.data()),name.size()};
}
}

std::shared_ptr<const Clip> load_clip(const std::filesystem::path &path) {
    Decoder decoder(path);
    constexpr size_t limit=size_t(longestClip*rate)*channels;
    if (decoder.seconds()>longestClip+.05) throw std::runtime_error("longer than 10 seconds");
    auto clip=std::make_shared<Clip>();
    std::vector<float> block;
    double at{};
    while (decoder.read(block,at)) {
        // Lossy files can be a little longer than they say.
        const auto take=std::min(block.size(),limit-std::min(limit,clip->samples.size()));
        for (size_t i=0;i<take;++i) clip->samples.push_back(int16_t(std::lrint(std::clamp(block[i],-1.f,1.f)*32767)));
        if (take<block.size()) break;
    }
    if (clip->samples.size()<channels) throw std::runtime_error("no sound in the file");
    clip->samples.shrink_to_fit();
    return clip;
}

void Mixer::end(Voice &v,float fade) {
    v.ending=true;
    v.target=0;
    v.fade=std::max(fade,cutSeconds);
}
void Mixer::start(const Cue &cue,std::shared_ptr<const Clip> clip) {
    if (!clip || clip->samples.size()<channels) return;
    if (playing()>=most)
        if (const auto it=std::find_if(voices.begin(),voices.end(),[](const Voice &v) {return !v.ending;});it!=voices.end()) end(*it,cutSeconds);
    Voice v{cue,std::move(clip)};
    v.cue.pitch=std::clamp(cue.pitch,.1f,4.f);
    v.cue.volume=std::clamp(cue.volume,0.f,4.f);
    v.left=cue.left;
    v.right=cue.right;
    // Only a loop fades in. A click or a voice has its own beginning.
    v.level=cue.loop && cue.fade>0?0.f:1.f;
    v.fade=std::max(cue.fade,cutSeconds);
    voices.push_back(std::move(v));
}
void Mixer::stop(uint32_t key) {for (auto &v:voices) if (v.cue.key==key && !v.ending) end(v,v.cue.fade);}
void Mixer::stop() {for (auto &v:voices) end(v,std::min(v.cue.fade,.1f));}
void Mixer::place(uint32_t key,float left,float right) {
    for (auto &v:voices) if (v.cue.key==key) {v.cue.left=left;v.cue.right=right;}
}
size_t Mixer::playing() const {return size_t(std::count_if(voices.begin(),voices.end(),[](const Voice &v) {return !v.ending;}));}

void Mixer::mix(std::span<float> out) {
    std::fill(out.begin(),out.end(),0.f);
    const size_t frames=out.size()/channels;
    const bool ducking=std::any_of(voices.begin(),voices.end(),[](const Voice &v) {return v.cue.duck && !v.ending;});
    const float step=1/float(rate),duckStep=step*(1-quiet)/duckSeconds[ducking?0:1],glide=step/glideSeconds;
    const float before=low;
    for (auto &v:voices) {
        const auto &samples=v.clip->samples;
        const size_t length=samples.size()/channels;
        const float fade=step/v.fade,volume=v.cue.volume*bus[std::min<size_t>(v.cue.bus,soundBuses-1)]/32768;
        const bool music=v.cue.bus==soundBuses-1 && !v.cue.duck;
        float dip=before;
        for (size_t i=0;i<frames;++i) {
            if (v.at>=double(length)) {
                if (!v.cue.loop) break;
                v.at=std::fmod(v.at,double(length));
            }
            const auto a=size_t(v.at);
            const auto b=a+1<length?a+1:v.cue.loop?0:a;
            const float t=float(v.at-double(a));
            v.level=approach(v.level,v.target,fade);
            v.left=approach(v.left,v.cue.left,glide);
            v.right=approach(v.right,v.cue.right,glide);
            float gain=volume*v.level;
            if (music) {
                dip=approach(dip,ducking?quiet:1.f,duckStep);
                gain*=dip;
            }
            out[i*2]+=(float(samples[a*2])*(1-t)+float(samples[b*2])*t)*gain*v.left;
            out[i*2+1]+=(float(samples[a*2+1])*(1-t)+float(samples[b*2+1])*t)*gain*v.right;
            v.at+=v.cue.pitch;
        }
    }
    low=approach(low,ducking?quiet:1.f,duckStep*float(frames));
    std::erase_if(voices,[&](const Voice &v) {
        return (v.ending && v.level<=0) || (!v.cue.loop && v.at>=double(v.clip->samples.size()/channels));
    });
}

struct Sounds::State {
    struct Entry {std::filesystem::path file;std::shared_ptr<const Clip> clip;uint64_t used{};};
    struct Waiting {Cue cue;std::filesystem::path file;uint64_t since{};};
    std::mutex guard;
    std::condition_variable wake;
    // Under guard.
    Mixer mixer;
    std::vector<Entry> cache;
    std::vector<Waiting> waiting;       // for their file to be read
    std::deque<std::filesystem::path> reading;
    std::vector<std::string> problems;
    uint64_t clock{},started{},failed{},generation{};
    size_t bytes{};
    bool quit{},mixing{},loading{};
    std::thread worker;
    std::atomic<float> low{1};

    std::shared_ptr<const Clip> cached(const std::filesystem::path &file) {
        for (auto &e:cache) if (e.file==file) {e.used=++clock;return e.clip;}
        return {};
    }
    void keep(const std::filesystem::path &file,std::shared_ptr<const Clip> clip) {
        const auto size=clip->samples.size()*sizeof(int16_t);
        while (bytes+size>cacheBytes && !cache.empty()) {
            const auto oldest=std::min_element(cache.begin(),cache.end(),[](const Entry &a,const Entry &b) {return a.used<b.used;});
            bytes-=oldest->clip->samples.size()*sizeof(int16_t);
            cache.erase(oldest);
        }
        cache.push_back({file,std::move(clip),++clock});
        bytes+=size;
    }
    void ensure_loader(const std::shared_ptr<State> &self);
    void ensure_mixer(const std::shared_ptr<State> &self);
    void load();
    void run();
    void play();
};
// Reads the files that are due, then ends. Holds the state alive, not the
// player, so nothing ever waits for a codec.
void Sounds::State::load() {
    const Apartment apartment;
    for (std::unique_lock lock(guard);;) {
        if (quit || reading.empty()) {loading=false;return;}
        const auto file=std::move(reading.front());
        reading.pop_front();
        const bool wanted=std::any_of(waiting.begin(),waiting.end(),[&](const Waiting &w) {return w.file==file;});
        if (cached(file) || (!wanted && bytes>=aheadBytes)) continue;
        const auto now=generation;
        lock.unlock();
        std::shared_ptr<const Clip> clip;
        std::string why;
        try {clip=load_clip(file);}
        catch (const std::exception &e) {why=e.what();}
        catch (const DeviceLost &) {why="unreadable";}
        lock.lock();
        if (clip && now==generation) keep(file,clip);
        if (!clip) {
            ++failed;
            problems.push_back(name_of(file)+": "+why);
        }
        for (const auto &w:waiting) if (w.file==file && clip) mixer.start(w.cue,clip);
        std::erase_if(waiting,[&](const Waiting &w) {return w.file==file;});
        wake.notify_all();
    }
}
void Sounds::State::ensure_loader(const std::shared_ptr<State> &self) {
    if (loading || reading.empty()) return;
    loading=true;
    std::thread([self] {self->load();}).detach();
}
void Sounds::State::ensure_mixer(const std::shared_ptr<State> &self) {
    if (!worker.joinable()) worker=std::thread([s=self.get()] {s->run();});
    wake.notify_all();
}
// Feeds the device until nothing has sounded for a while.
void Sounds::State::play() {
    AudioOutput output(aheadSeconds);
    std::vector<float> block;
    bool started{};
    auto last=std::chrono::steady_clock::now();
    for (;;) {
        const auto room=output.capacity()-std::min(output.capacity(),output.queued());
        if (room) {
            block.resize(size_t(room)*channels);
            {
                std::lock_guard lock(guard);
                if (quit) return;
                if (!mixer.idle()) last=std::chrono::steady_clock::now();
                mixer.mix(block);
                low.store(mixer.duck(),std::memory_order_relaxed);
            }
            std::copy(block.begin(),block.end(),output.lock(room));
            output.unlock(room);
            if (!started) {output.run(true);started=true;}
        }
        if (std::chrono::steady_clock::now()-last>idleTime) return;
        std::unique_lock lock(guard);
        wake.wait_for(lock,std::chrono::milliseconds(8),[&] {return quit;});
    }
}
void Sounds::State::run() {
    const Apartment apartment;
    for (;;) {
        {
            std::unique_lock lock(guard);
            mixing=false;
            wake.wait(lock,[&] {return quit || !mixer.idle();});
            if (quit) return;
            mixing=true;
        }
        try {play();}
        catch (const DeviceLost &) {
            // Windows needs a moment to name the next default output.
            std::unique_lock lock(guard);
            wake.wait_for(lock,std::chrono::milliseconds(300),[&] {return quit;});
        }
        catch (const std::exception &e) {
            // Without an output nothing can be heard. Do not try again
            // before the next sound.
            std::lock_guard lock(guard);
            ++failed;
            problems.push_back(e.what());
            mixer={};
            low=1;
        }
    }
}

Sounds::Sounds():state(std::make_shared<State>()) {}
Sounds::~Sounds() {
    {
        std::lock_guard lock(state->guard);
        state->quit=true;
    }
    state->wake.notify_all();
    if (state->worker.joinable()) state->worker.join();
}
void Sounds::preload(std::vector<std::filesystem::path> files) {
    std::lock_guard lock(state->guard);
    ++state->generation;
    state->cache.clear();
    state->bytes=0;
    state->waiting.clear();
    state->reading.assign(std::make_move_iterator(files.begin()),std::make_move_iterator(files.end()));
    state->ensure_loader(state);
}
void Sounds::play(const Cue &cue,const std::filesystem::path &file) {
    std::lock_guard lock(state->guard);
    ++state->started;
    if (auto clip=state->cached(file)) state->mixer.start(cue,std::move(clip));
    else {
        state->waiting.push_back({cue,file});
        state->reading.push_front(file);
        state->ensure_loader(state);
    }
    state->ensure_mixer(state);
}
void Sounds::stop(uint32_t key) {
    std::lock_guard lock(state->guard);
    std::erase_if(state->waiting,[&](const auto &w) {return w.cue.key==key;});
    state->mixer.stop(key);
}
void Sounds::stop() {
    std::lock_guard lock(state->guard);
    state->waiting.clear();
    state->mixer.stop();
}
void Sounds::place(uint32_t key,float left,float right) {
    std::lock_guard lock(state->guard);
    for (auto &w:state->waiting) if (w.cue.key==key) {w.cue.left=left;w.cue.right=right;}
    state->mixer.place(key,left,right);
}
void Sounds::levels(const std::array<float,soundBuses> &value) {
    std::lock_guard lock(state->guard);
    state->mixer.levels(value);
}
float Sounds::duck() const {return state->low.load(std::memory_order_relaxed);}
Sounds::Report Sounds::report() {
    std::lock_guard lock(state->guard);
    Report r{state->started,state->failed,state->mixer.playing(),state->bytes,state->worker.joinable(),{}};
    r.problems.swap(state->problems);
    return r;
}

Gains hear(std::array<float,3> p,float closest,float farthest) {
    const float distance=std::sqrt(p[0]*p[0]+p[1]*p[1]+p[2]*p[2]);
    if (!std::isfinite(distance)) return {};
    const float t=farthest>closest?std::clamp((distance-closest)/(farthest-closest),0.f,1.f):distance<=closest?0.f:1.f;
    const float volume=(1-t)*(1-t);
    // Close to the head a sound has no side. The two gains keep their power.
    const float flat=std::sqrt(p[0]*p[0]+p[2]*p[2]);
    const float side=flat>1e-4f?p[0]/flat*std::min(flat,1.f):0;
    const float turn=(side+1)*.785398163f;
    return {volume*std::cos(turn)*1.41421356f,volume*std::sin(turn)*1.41421356f};
}
}
