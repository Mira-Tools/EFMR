#pragma once
#include "state.h"

namespace ef::vk {
struct EditSource;
void prewarm_variants(GraphicsPipeline &layout,bool speculate=true) noexcept;
void forget_warmed_scripts(GraphicsPipeline &layout);
VkPipeline take_warmed(std::shared_ptr<WarmVariant> &pending);
enum class WarmState { Pending, Ready, Failed, Lost };
WarmState warm_state(const std::shared_ptr<WarmVariant> &pending);
// Queues a draw's edits. Null while the worker has enough to do.
std::shared_ptr<WarmVariant> warm_program(EditSource source);
VkPipeline demand_variant(GraphicsPipeline &layout,bool wide,const GraphicsPipeline::Variant *effect,
                          bool rain,bool noFade=false);
void report_other_variant(const GraphicsPipeline &layout,bool wide,bool rain,bool noFade,
                          const char *mode,uint64_t ns,bool cached);
} // namespace ef::vk
