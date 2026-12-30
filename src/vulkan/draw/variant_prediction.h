#pragma once
#include "state.h"

namespace ef::vk {
struct VariantRequest {
    // NoFade denotes the original layout. The flag independently selects
    // visibility editing, including on top of a material effect.
    FragmentMode mode;
    bool wide,rain,noFade;
    bool effect() const {return mode!=FragmentMode::NoFade;}
    unsigned slot() const {return (unsigned(mode)<<3) | (noFade<<2) | (rain<<1) | unsigned(wide);}
    bool depth(const GraphicsPipeline &g) const;
    bool supported(const GraphicsPipeline &g) const;
    const char *name() const;
};
struct WarmClaim {
    const char *reason="unseen";
    uint64_t cost{};
    bool waited{};
};
enum class WarmAdmission {Accepted,Full,Throttled};
WarmAdmission schedule_warm(const GraphicsPipeline &g,VariantRequest request,unsigned priority,
                            std::shared_ptr<WarmVariant> &out);
VkPipeline claim_warm(std::shared_ptr<WarmVariant> &pending,WarmClaim &claim,const GraphicsPipeline *owner=nullptr);
} // namespace ef::vk
