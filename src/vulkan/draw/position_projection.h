#pragma once
#include "script/scripts.h"

namespace ef::vk {
struct CommandState;
struct GraphicsPipeline;

// Projection has to complete before the script's next compute dispatch.
// Roll back published views if the caller subsequently keeps the game draw.
class ProjectionCall final : public PositionProjector {
    const CommandState &state;
    const GraphicsPipeline &pipeline;
    struct Save {
        std::shared_ptr<Data> target;
        Data previous;
    };
    std::vector<Save> undo;
public:
    ProjectionCall(const CommandState &s,const GraphicsPipeline &p):state(s),pipeline(p) {}
    ~ProjectionCall();
    void commit() {undo.clear();}
    bool project(const Input &,const DrawSlots &,const Draw &,const View &,u32 offset) noexcept override;
};
}
