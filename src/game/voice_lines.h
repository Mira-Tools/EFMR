#pragma once
#include "voice_pack.h"
#include "voice_settings.h"
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// Decides which version of a short line the sound engine reads. Each of them
// is an event with a bank of its own, of which every language has one under
// the same number. The game reads it when the line is first played, keeps it
// for a while and drops it again. So a line gets its version when its bank
// is opened, and one that is in memory in another version has to go first.
namespace ef::voices {
// A bank in the language it is asked for, with this recording if not 0.
struct Reading {
    int8_t language=-1;
    uint32_t custom{};
    bool operator==(const Reading &) const=default;
};
struct Plan {
    int8_t current=-1;             // the language everybody uses
    std::vector<Choice> speakers;  // who speaks another one
    std::array<bool,LanguageCount> open{}; // languages whose recordings are there
    std::shared_ptr<const Table> table;
};
class Lines {
public:
    void plan(Plan next);
    // Whether anything has to be decided at all. Any thread.
    bool active() const {return busy.load(std::memory_order_acquire);}

    // Before the game plays a line. True if the engine may have it in memory
    // in another version than it should be.
    bool before(uint32_t event,std::string_view speaker);
    // Lines that are in memory in another version than they should be, and
    // one of them that the game let go of.
    std::vector<uint32_t> outdated() const;
    void dropped(uint32_t event);
    // The length of a line that a package supplies, otherwise 0.
    float seconds(int32_t voice) const;

    // For the threads of the sound engine. How to read the bank of an event;
    // nothing if it is none of ours.
    std::optional<Reading> bank(uint32_t event);
    void opened(uint32_t event,Reading asked,bool translated);
    // Whether the sounds in the banks matter.
    bool curious() const;
    // `source` is the recording it still plays, in the language the bank is
    // in; 0 if it got another one.
    void sound(uint32_t event,Reading asked,int language,uint32_t object,uint32_t source);
    // The language of a recording that a bank in another language refers to.
    int language(uint32_t source) const;
    std::vector<int> languages() const;
    Supply recording(uint32_t id) const;
    Supply file(std::wstring_view name) const;
    // A recording that turned out to be unusable. Its line stays as it was.
    void refuse(uint32_t id,std::string why);

    struct Counts {
        uint64_t translated{},supplied{};
        bool operator==(const Counts &) const=default;
    };
    Counts counts() const;
    std::vector<std::string> refusals() const;
    void served() {supplied.fetch_add(1,std::memory_order_relaxed);}
private:
    struct Event {
        std::string speaker;
        std::optional<Reading> loaded; // as far as is known
        bool mixed{};                  // another event changed a sound they share
        bool gone{};                   // dropped since
    };
    mutable std::mutex guard;
    Plan now;
    std::unordered_map<uint32_t,Event> events;
    std::unordered_map<uint32_t,std::vector<uint32_t>> owners; // of a sound
    std::unordered_map<uint32_t,int8_t> sources;
    std::unordered_map<uint32_t,Supply> given;  // also of packages that went
    std::unordered_map<uint32_t,std::string> refused;
    std::atomic<bool> busy{};
    std::atomic<uint64_t> translated{},supplied{};
    Reading wanted(uint32_t event,const std::string &speaker) const;
    void settle();
};
}
