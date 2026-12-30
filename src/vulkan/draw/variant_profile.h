#pragma once
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>

namespace ef::vk {
// Hints can request compilation only. They never identify a reusable handle
// or contain input to the driver. Separate colour, depth and stencil passes
// even when the entry points and skinning layout happen to be the same.
struct VariantFamily {
    uint64_t vertex{},pixel{};
    uint32_t stride{},outputs{},extras{},pass{};
    auto operator<=>(const VariantFamily &) const=default;
};
struct VariantProfile {
    static constexpr size_t capacity=4096;
    // Zero means never consumed. The remaining values are the observed peak
    // cost rounded up to milliseconds, capped at 255. Only read slots for
    // modes that are eligible in the current game pipeline.
    using Costs=std::array<uint8_t,64>;
    struct Row { VariantFamily key; Costs costs; };
    std::map<VariantFamily,Costs> history;
    bool dirty{};
    // Workers only publish completed costs here. The registry owns history
    // and first-use diagnostics, including the snapshots handed to storage.
    std::mutex backgroundLock;
    struct Background {
        uint32_t built{},failed{};
        uint64_t ns{},longest{};
    } background;
    struct Slow {
        uint64_t ns{};
        uint32_t frame{},vs{},ps{};
        const char *mode{},*reason{};
        bool wide{},rain{},noFade{},cached{};
    };
    struct Window {
        uint32_t learned{},ready{},waited{},sync{},learnedMisses{};
        uint64_t syncNs{};
        std::array<Slow,6> slow{};
    } window;
};
} // namespace ef::vk
