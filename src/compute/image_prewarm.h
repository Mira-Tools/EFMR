#pragma once
#include "file_textures.h"
#include <chrono>
#include <future>
#include <unordered_set>

namespace ef {
struct DecodedImage {
    FileTextures::Probe probe;
    ImagePixels pixels;
    std::unique_ptr<unsigned char[]> storage;
    size_t bytes{};
    static std::unique_ptr<DecodedImage> read(const std::filesystem::path &file,FileTextures::Probe probe);
};

// Hints never supply file names or image contents. Only a current script
// declaration can start a job, and the uploader checks its exact version.
class ImagePrewarm {
    using Path=std::filesystem::path;
    using Clock=std::chrono::steady_clock;
    struct Pair {uint64_t trigger,target;};
    struct Anchor {uint64_t key;Clock::time_point time;unsigned count{};};
    struct Job {
        Path path;
        std::future<std::unique_ptr<DecodedImage>> future;
        Clock::time_point until;
    };
    Path file;
    std::vector<Pair> history,learned;
    std::vector<Anchor> recent;
    std::unordered_map<uint64_t,std::vector<Path>> plan;
    std::unordered_set<uint64_t> seen,queued;
    std::array<Job,2> jobs;
    size_t active{};
    Clock::time_point firstRequest{},nextSave{};
    std::future<bool> saving;
    size_t submitted{};
    bool startup=true;
    std::vector<Pair> snapshot() const;
    static bool publish(const Path &file,const std::vector<Pair> &records);
    void reap();
    void schedule(uint64_t key);
public:
    ~ImagePrewarm();
    void open(const Path &base);
    void resolve(const std::function<Path(uint64_t)> &lookup);
    void reset();
    void expire();
    void visit(const Path &path);
    void remember(const Path &path,uint64_t decodeNs);
    bool pending(const Path &path) const;
    struct Reservation {
        ImagePrewarm &owner;
        size_t slots;
        ~Reservation() {owner.active-=slots;}
    };
    Reservation reserve(size_t slots) {active+=slots;return {*this,slots};}
    size_t free_slots() const {return jobs.size()-active;}
    std::unique_ptr<DecodedImage> take(const Path &path,const FileVersion &version);
};
}
