#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

// Short sounds next to the game's own, mixed on one thread that exists only
// from the first sound on and sleeps between them.
namespace ef::motion {
// Decoded to 48 kHz stereo.
struct Clip {std::vector<int16_t> samples;};
inline constexpr double longestClip=10;
// Throws std::runtime_error when the file cannot be decoded or is longer.
std::shared_ptr<const Clip> load_clip(const std::filesystem::path &path);

inline constexpr size_t soundBuses=3;
struct Cue {
    uint32_t key{};        // the owner's name for it, shared by repeated starts
    uint8_t bus{};
    float volume=1,pitch=1,fade=.05f;
    bool loop{},duck{};    // duck lowers the last bus and the performance's music
    float left=1,right=1;
};

// The sum of all voices. No thread, no device.
class Mixer {
public:
    static constexpr size_t most=16;
    // One more than fits ends the oldest.
    void start(const Cue &cue,std::shared_ptr<const Clip> clip);
    void stop(uint32_t key);
    void stop();
    void place(uint32_t key,float left,float right);
    void levels(const std::array<float,soundBuses> &value) {bus=value;}
    // Fills interleaved stereo at 48 kHz.
    void mix(std::span<float> out);
    // Those that were not told to end.
    size_t playing() const;
    bool idle() const {return voices.empty();}
    // What music should be multiplied with now.
    float duck() const {return low;}
private:
    struct Voice {
        Cue cue;
        std::shared_ptr<const Clip> clip;
        double at{};           // in frames of the clip
        float level{},target=1; // of the fade
        float left{},right{};
        float fade{};
        bool ending{};
    };
    std::vector<Voice> voices; // oldest first
    std::array<float,soundBuses> bus{1,1,1};
    float low=1;
    static void end(Voice &v,float fade);
};

class Sounds {
    struct State;
    std::shared_ptr<State> state;
public:
    Sounds();
    ~Sounds();
    Sounds(const Sounds &)=delete;
    Sounds &operator=(const Sounds &)=delete;
    // Forgets what is decoded and reads these files ahead, as far as memory
    // for them goes. The others are read when they are first played.
    void preload(std::vector<std::filesystem::path> files);
    void play(const Cue &cue,const std::filesystem::path &file);
    void stop(uint32_t key);
    void stop();
    void place(uint32_t key,float left,float right);
    void levels(const std::array<float,soundBuses> &value);
    float duck() const;
    struct Report {
        uint64_t started{},failed{};
        size_t playing{},bytes{};
        bool thread{};
        std::vector<std::string> problems; // since the last report
    };
    Report report();
};

// Gains of a source for a listener that looks along +Z. Volume falls off
// between two distances. The position is relative to the listener.
struct Gains {float left{},right{};};
Gains hear(std::array<float,3> position,float closest,float farthest);
}
