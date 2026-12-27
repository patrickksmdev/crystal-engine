#pragma once

#include <vulkan/vulkan.h>

namespace nvn::postprocess {

// 0 = Off, 1 = Sharp Bilinear, 2 = CRT Scanlines, 3 = Warm LCD
void set_mode(int mode);
int get_mode();
void set_intensity(float intensity);
float get_intensity();

// Applies the selected post-process shader in-place on `image` (entered and exited
// in VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL). No-op when mode == 0.
void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent, VkFormat format);

void shutdown();

}  // namespace nvn::postprocess
