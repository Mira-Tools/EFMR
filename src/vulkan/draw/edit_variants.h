#pragma once
#include "state.h"

namespace ef {struct Packet;struct Input;}
namespace ef::vk {
// Where the values of DrawEdits start in the extra uniform block: behind
// the emission's four, or behind the parameters of a ShaderRegex variant.
constexpr u32 edit_offset(FragmentMode mode) {return mode==FragmentMode::Script?4112:16;}
// What of a draw's edits this pass can show on top of the given variant.
// None of it when nothing in the pass reads the coordinates.
std::optional<EditKey> edit_key(GraphicsPipeline &layout,const Input &input,const Packet &packet,
                                FragmentMode mode,bool wide,bool rain);
std::shared_ptr<CustomPipeline> edit_pipeline(GraphicsPipeline &layout,const EditKey &key);
} // namespace ef::vk
