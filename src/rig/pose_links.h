#pragma once
#include "efmi/resources.h"

namespace ef::rig {
// A ticket is created by one script VM for one actor, component and frame.
// Its lifetime is independent of both the VM and the command recording.
struct PoseTicket {};
using Ticket=std::shared_ptr<const PoseTicket>;

// Works out the rows of one lane from the supplier's palette instead of
// copying them. Runs once all components of the lane are in.
struct PoseRecipe {
    virtual ~PoseRecipe()=default;
    virtual bool write(std::span<const unsigned char> palette,uint64_t revision,u32 lane,
                       std::span<unsigned char> out) const=0;
};

struct PoseWait {
    Ticket ticket;
    std::shared_ptr<const Bytes> target;
    size_t source{},destination{},span{},bytes{};
    u32 missing{};
    std::shared_ptr<const PoseRecipe> recipe;
    // Draw with the last pose of a component that never arrives.
    bool keep{};
};
struct PoseArrival {
    Ticket ticket;
    View palette;
    u32 written{};
    uint64_t revision{};
};
struct PoseLinks {
    std::vector<PoseWait> waits;
    std::vector<PoseArrival> arrivals;
};
} // namespace ef::rig
