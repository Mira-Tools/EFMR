#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>

// Follows a sound bank of Wwise 2023.1 while the engine reads it, to learn
// which recordings its sounds play. The bytes come in pieces of any size.
namespace ef::voices {
struct BankSound {
    uint32_t object{},plugin{},source{};
    uint8_t stream{}; // 0 in memory, 1 streamed behind a start in memory, 2 streamed
    // The plug-in that decodes it, if it is one of the engine's own.
    uint32_t encoding() const {return (plugin&0xffff)==1?plugin>>16:0;}
};
class BankReader {
public:
    // What every sound with this encoding gets instead of its recording.
    struct Change {uint32_t source{},size{},encoding{};};
    std::function<void(const BankSound &)> found; // with the source the bank had
    Change change;
    size_t sounds{},changed{};

    BankReader()=default;
    // Bytes at this position of the bank, in which the sounds are changed.
    // Positions have to go up. What follows a gap is only read if the gap is
    // in a part that does not matter.
    void feed(uint64_t position,uint8_t *data,size_t size);
    bool broken() const {return state==Broken;}
    // All sounds are known. They come before everything that refers to them.
    bool done() const {return state==Done;}
private:
    enum State : uint8_t {Chunk,Skip,Count,Object,Sound,Broken,Done};
    State state{};
    State after{};          // what follows the part that is skipped
    uint64_t expected{};
    uint64_t left{};        // to skip
    uint8_t head[18]{};
    size_t have{};
    uint32_t objects{};
    uint32_t length{};      // of the object or chunk
    bool first=true,apply{};
    BankSound sound;
    void go(State next);
    void skip(uint64_t n,State next);
};
}
