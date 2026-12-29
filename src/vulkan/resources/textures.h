#pragma once
#include "images.h"
#include "descriptors.h"

namespace ef::vk {
bool original_pixels(VkImageView handle,uint64_t serial,uint64_t revision,ef::ImagePixels *out);
void bind_difference(DescriptorState::ImageInfo &image,const DescriptorState::ViewInfo &view,Data &out);
} // namespace ef::vk
