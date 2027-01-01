#pragma once
#include <windows.h>
#include <objbase.h>
#include <cstdint>
#include <memory>

// Shared by the players of music and sounds, each on its own thread.
namespace ef::motion {
// The output went away: unplugged, or taken over by another mode.
struct DeviceLost {};
// Throws DeviceLost, or std::runtime_error naming the step.
void check(HRESULT result,const char *step);

struct Apartment {
    const HRESULT result=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~Apartment() {if (SUCCEEDED(result)) CoUninitialize();}
};

// The default output device, shared with the game. Stereo floats at 48 kHz.
class AudioOutput {
    struct State;
    std::unique_ptr<State> state;
public:
    static constexpr uint32_t rate=48000,channels=2;
    // The device keeps this much ahead of the listener.
    explicit AudioOutput(double seconds);
    ~AudioOutput();
    AudioOutput(const AudioOutput &)=delete;
    AudioOutput &operator=(const AudioOutput &)=delete;
    uint32_t capacity() const;
    uint32_t queued() const;
    // Room for this many frames, at most capacity less queued. Give them
    // back filled.
    float *lock(uint32_t frames);
    void unlock(uint32_t frames);
    void run(bool on);
    // Seconds heard since the start, and when that was in 100 ns.
    double heard(uint64_t &when) const;
};
}
