#pragma once
#include <vulkan/vulkan.h>
#include <cstdint>

namespace ef::vk {
// Process usage and the driver's current budget on the largest local heap.
// This query neither enables device extensions nor changes the game's limits.
struct MemoryBudget {
    VkPhysicalDevice gpu{};
    uint32_t local{};
    uint64_t capacity{},usage{},limit{},peak{},next{};
    // System memory the driver uses for this process, including anything
    // Windows moved off a full graphics card.
    uint64_t shared{};
    void start(VkPhysicalDevice,const VkPhysicalDeviceMemoryProperties &,uint32_t version);
    // Room for data that can also stay in system memory. The last part of
    // the budget is left to the game.
    bool spare(uint64_t bytes) const {return !limit || usage+bytes<=limit-limit/16;}
    bool due(uint64_t ms);
    void sample();
};
} // namespace ef::vk
