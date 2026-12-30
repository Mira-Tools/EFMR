#pragma once
#include "state.h"

namespace ef::vk {
void prewarm_variants(GraphicsPipeline &layout,bool speculate=true) noexcept;
void forget_warmed_scripts(GraphicsPipeline &layout);
VkPipeline take_warmed(std::shared_ptr<WarmVariant> &pending);
VkPipeline demand_variant(GraphicsPipeline &layout,bool wide,const GraphicsPipeline::Variant *effect,
                          bool rain,bool noFade=false);
void report_other_variant(const GraphicsPipeline &layout,bool wide,bool rain,bool noFade,
                          const char *mode,uint64_t ns,bool cached);
} // namespace ef::vk
