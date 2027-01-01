#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>

// Pictures of a video file for a texture. Windows decodes them, a little
// ahead of the time asked for, on a thread of its own.
namespace ef::motion {
// Decodes the picture track into BGRA rows from top to bottom. One thread.
class VideoDecoder {
    struct State;
    std::unique_ptr<State> state;
public:
    // Larger pictures arrive reduced to this many pixels on the long edge.
    static constexpr uint32_t longest=2048;
    // Throws std::runtime_error when the file has no picture to decode.
    explicit VideoDecoder(const std::filesystem::path &path);
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder &)=delete;
    VideoDecoder &operator=(const VideoDecoder &)=delete;
    uint32_t width() const;
    uint32_t height() const;
    double seconds() const; // 0 when unknown
    // To the last complete picture at or before this time.
    void seek(double seconds);
    // The next picture and when it starts. False at the end.
    bool next(double &at);
    // When the one after it starts, infinite for the last.
    double following() const;
    // The pixels of the current picture, width by height by four bytes.
    void copy(std::span<uint8_t> bgra) const;
};

// The levels below the first, each half of the one above.
struct PictureLevels {
    struct Level {uint32_t width,height;size_t offset;};
    std::array<Level,12> levels{};
    uint32_t count{};
    size_t bytes{};
    PictureLevels()=default;
    PictureLevels(uint32_t width,uint32_t height);
    // Fills them in place, from the first.
    void reduce(std::span<uint8_t> bgra) const;
};

// Keeps the next pictures ready in memory that the caller provides.
class Video {
public:
    static constexpr size_t slots=3;
    // Memory for one slot, called on the decoding thread once the size is
    // known. Empty memory ends the video.
    using Storage=std::function<std::span<uint8_t>(size_t slot,size_t bytes)>;
    Video(std::filesystem::path path,Storage storage);
    ~Video();
    Video(const Video &)=delete;
    Video &operator=(const Video &)=delete;

    // The time that the texture shows now. It may jump. The decoder works
    // only for a moment after each call. A loop may wrap at the end or
    // keep counting, both continue without a gap.
    void want(double seconds,bool loop);
    struct Picture {size_t slot{};double at{};};
    // The latest picture that is due and was not taken yet. Its slot stays
    // untouched until it is released.
    std::optional<Picture> take();
    void release(size_t slot);
    // Ends the work without waiting for it. Destroy it once it has ended.
    void finish();
    bool ended() const {return done.load(std::memory_order_acquire);}

    struct Status {
        PictureLevels levels;    // none before the file is open
        double length{};
        std::string problem;     // the video ended for good
        uint64_t decoded{},skipped{},seeks{};
        bool working{};
    };
    Status status() const;
private:
    enum class Slot : uint8_t { Free, Ready, Taken };
    struct Held {Slot state{};double at{};std::span<uint8_t> memory;};
    std::filesystem::path path;
    Storage storage;
    mutable std::mutex guard;
    std::condition_variable wake;
    std::array<Held,slots> held;
    Status now;
    double target{},previous{};   // target counts on over the laps of a loop
    int64_t lap{};
    double shown{};
    bool loop{},asked{},quit{},first{true};
    std::chrono::steady_clock::time_point last{};
    std::atomic<bool> done{};
    std::thread worker;
    void decode();
    bool idle() const;
    void place(double seconds);
};
}
