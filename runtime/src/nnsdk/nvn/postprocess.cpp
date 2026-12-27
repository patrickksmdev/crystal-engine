#include "nnsdk/nvn/postprocess.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <vector>

#include "nnsdk/nvn/nvn.h"
#include "nnsdk/nvn/postprocess_spv.h"
#include "nnsdk/nvn/vk.h"

namespace nvn::postprocess {

namespace {

std::atomic<int> g_mode{0};
std::atomic<float> g_intensity{0.65f};
std::atomic<float> g_saturation{1.0f};
std::atomic<float> g_contrast{1.0f};
std::atomic<float> g_gamma{1.0f};

struct PushConstants {
    float dst_w;
    float dst_h;
    float inv_w;
    float inv_h;
    float intensity;
    int32_t mode;
    float saturation;
    float contrast;
    float gamma;
    float pad;
};

struct TargetCache {
    VkImage image = VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
};

std::mutex g_mu;
VkFormat g_format = VK_FORMAT_UNDEFINED;
VkRenderPass g_render_pass = VK_NULL_HANDLE;
VkDescriptorSetLayout g_desc_layout = VK_NULL_HANDLE;
VkDescriptorPool g_desc_pool = VK_NULL_HANDLE;
VkDescriptorSet g_desc_set = VK_NULL_HANDLE;
VkPipelineLayout g_pipe_layout = VK_NULL_HANDLE;
VkPipeline g_pipeline = VK_NULL_HANDLE;
VkSampler g_sampler = VK_NULL_HANDLE;

VkImage g_src_image = VK_NULL_HANDLE;
VkDeviceMemory g_src_mem = VK_NULL_HANDLE;
VkImageView g_src_view = VK_NULL_HANDLE;
VkExtent2D g_src_extent{};

std::vector<TargetCache> g_targets;

uint32_t find_mem_type(const VkPhysicalDeviceMemoryProperties& mp, uint32_t filter,
                       VkMemoryPropertyFlags props) {
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((filter & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return 0;
}

void image_barrier(VkCommandBuffer cmd, VkImage img,
                   VkImageLayout old_l, VkImageLayout new_l,
                   VkAccessFlags src_acc, VkAccessFlags dst_acc,
                   VkPipelineStageFlags src_stg, VkPipelineStageFlags dst_stg) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src_acc;
    b.dstAccessMask = dst_acc;
    b.oldLayout = old_l;
    b.newLayout = new_l;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, src_stg, dst_stg, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void destroy_targets_locked(VkDevice dev) {
    for (auto& t : g_targets) {
        if (t.fb) vkDestroyFramebuffer(dev, t.fb, nullptr);
        if (t.view) vkDestroyImageView(dev, t.view, nullptr);
    }
    g_targets.clear();
}

void destroy_src_locked(VkDevice dev) {
    if (g_src_view) { vkDestroyImageView(dev, g_src_view, nullptr); g_src_view = VK_NULL_HANDLE; }
    if (g_src_image) { vkDestroyImage(dev, g_src_image, nullptr); g_src_image = VK_NULL_HANDLE; }
    if (g_src_mem) { vkFreeMemory(dev, g_src_mem, nullptr); g_src_mem = VK_NULL_HANDLE; }
    g_src_extent = {};
}

void destroy_pipeline_locked(VkDevice dev) {
    destroy_targets_locked(dev);
    destroy_src_locked(dev);
    if (g_pipeline) { vkDestroyPipeline(dev, g_pipeline, nullptr); g_pipeline = VK_NULL_HANDLE; }
    if (g_pipe_layout) { vkDestroyPipelineLayout(dev, g_pipe_layout, nullptr); g_pipe_layout = VK_NULL_HANDLE; }
    if (g_desc_pool) { vkDestroyDescriptorPool(dev, g_desc_pool, nullptr); g_desc_pool = VK_NULL_HANDLE; g_desc_set = VK_NULL_HANDLE; }
    if (g_desc_layout) { vkDestroyDescriptorSetLayout(dev, g_desc_layout, nullptr); g_desc_layout = VK_NULL_HANDLE; }
    if (g_sampler) { vkDestroySampler(dev, g_sampler, nullptr); g_sampler = VK_NULL_HANDLE; }
    if (g_render_pass) { vkDestroyRenderPass(dev, g_render_pass, nullptr); g_render_pass = VK_NULL_HANDLE; }
    g_format = VK_FORMAT_UNDEFINED;
}

bool ensure_pipeline_locked(VkContext* c, VkFormat format) {
    if (g_pipeline && g_format == format) return true;
    destroy_pipeline_locked(c->device);
    g_format = format;

    VkAttachmentDescription att{};
    att.format = format;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &ref;

    VkRenderPassCreateInfo rpci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpci.attachmentCount = 1;
    rpci.pAttachments = &att;
    rpci.subpassCount = 1;
    rpci.pSubpasses = &sub;
    if (vkCreateRenderPass(c->device, &rpci, nullptr, &g_render_pass) != VK_SUCCESS) return false;

    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 1.0f;
    if (vkCreateSampler(c->device, &sci, nullptr, &g_sampler) != VK_SUCCESS) return false;

    VkDescriptorSetLayoutBinding bind{};
    bind.binding = 0;
    bind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bind.descriptorCount = 1;
    bind.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dslci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dslci.bindingCount = 1;
    dslci.pBindings = &bind;
    if (vkCreateDescriptorSetLayout(c->device, &dslci, nullptr, &g_desc_layout) != VK_SUCCESS) return false;

    VkDescriptorPoolSize dps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.maxSets = 1;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &dps;
    if (vkCreateDescriptorPool(c->device, &dpci, nullptr, &g_desc_pool) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = g_desc_pool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &g_desc_layout;
    if (vkAllocateDescriptorSets(c->device, &dsai, &g_desc_set) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    plci.setLayoutCount = 1;
    plci.pSetLayouts = &g_desc_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(c->device, &plci, nullptr, &g_pipe_layout) != VK_SUCCESS) return false;

    VkShaderModule vert = VK_NULL_HANDLE;
    VkShaderModule frag = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smci.codeSize = sizeof(k_postprocess_vert_spv);
    smci.pCode = k_postprocess_vert_spv;
    if (vkCreateShaderModule(c->device, &smci, nullptr, &vert) != VK_SUCCESS) return false;
    smci.codeSize = sizeof(k_postprocess_frag_spv);
    smci.pCode = k_postprocess_frag_spv;
    if (vkCreateShaderModule(c->device, &smci, nullptr, &frag) != VK_SUCCESS) {
        vkDestroyShaderModule(c->device, vert, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;

    VkGraphicsPipelineCreateInfo gpci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpci.stageCount = 2;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &ds;
    gpci.layout = g_pipe_layout;
    gpci.renderPass = g_render_pass;
    VkResult res = vkCreateGraphicsPipelines(c->device, VK_NULL_HANDLE, 1, &gpci, nullptr, &g_pipeline);

    vkDestroyShaderModule(c->device, vert, nullptr);
    vkDestroyShaderModule(c->device, frag, nullptr);
    return res == VK_SUCCESS;
}

bool ensure_src_locked(VkContext* c, VkExtent2D extent, VkFormat format) {
    if (g_src_image && g_src_extent.width == extent.width && g_src_extent.height == extent.height) {
        return true;
    }
    destroy_src_locked(c->device);

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {extent.width, extent.height, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(c->device, &ici, nullptr, &g_src_image) != VK_SUCCESS) return false;

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(c->device, g_src_image, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = find_mem_type(c->memory, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(c->device, &mai, nullptr, &g_src_mem) != VK_SUCCESS) return false;
    vkBindImageMemory(c->device, g_src_image, g_src_mem, 0);

    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = g_src_image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = format;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(c->device, &ivci, nullptr, &g_src_view) != VK_SUCCESS) return false;

    VkDescriptorImageInfo dii{};
    dii.sampler = g_sampler;
    dii.imageView = g_src_view;
    dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet wds{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    wds.dstSet = g_desc_set;
    wds.dstBinding = 0;
    wds.descriptorCount = 1;
    wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    wds.pImageInfo = &dii;
    vkUpdateDescriptorSets(c->device, 1, &wds, 0, nullptr);

    g_src_extent = extent;
    return true;
}

TargetCache* get_target_locked(VkDevice dev, VkImage img, VkExtent2D ext, VkFormat fmt) {
    for (auto& t : g_targets) {
        if (t.image == img && t.extent.width == ext.width && t.extent.height == ext.height && t.format == fmt) {
            return &t;
        }
    }
    if (g_targets.size() >= 8) destroy_targets_locked(dev);

    TargetCache t{};
    t.image = img;
    t.extent = ext;
    t.format = fmt;
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = img;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = fmt;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev, &ivci, nullptr, &t.view) != VK_SUCCESS) return nullptr;

    VkFramebufferCreateInfo fbci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fbci.renderPass = g_render_pass;
    fbci.attachmentCount = 1;
    fbci.pAttachments = &t.view;
    fbci.width = ext.width;
    fbci.height = ext.height;
    fbci.layers = 1;
    if (vkCreateFramebuffer(dev, &fbci, nullptr, &t.fb) != VK_SUCCESS) {
        vkDestroyImageView(dev, t.view, nullptr);
        return nullptr;
    }
    g_targets.push_back(t);
    return &g_targets.back();
}

}  // namespace

void set_mode(int mode) { g_mode.store(std::clamp(mode, 0, 3), std::memory_order_release); }
int get_mode() { return g_mode.load(std::memory_order_relaxed); }
void set_intensity(float intensity) { g_intensity.store(std::clamp(intensity, 0.0f, 1.0f), std::memory_order_release); }
float get_intensity() { return g_intensity.load(std::memory_order_relaxed); }
void set_saturation(float saturation) { g_saturation.store(std::clamp(saturation, 0.0f, 2.0f), std::memory_order_release); }
float get_saturation() { return g_saturation.load(std::memory_order_relaxed); }
void set_contrast(float contrast) { g_contrast.store(std::clamp(contrast, 0.5f, 1.5f), std::memory_order_release); }
float get_contrast() { return g_contrast.load(std::memory_order_relaxed); }
void set_gamma(float gamma) { g_gamma.store(std::clamp(gamma, 0.5f, 2.0f), std::memory_order_release); }
float get_gamma() { return g_gamma.load(std::memory_order_relaxed); }

void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent, VkFormat format) {
    const int mode = g_mode.load(std::memory_order_relaxed);
    const float sat = g_saturation.load(std::memory_order_relaxed);
    const float con = g_contrast.load(std::memory_order_relaxed);
    const float gam = g_gamma.load(std::memory_order_relaxed);
    const bool has_color = (std::fabs(sat - 1.0f) > 0.001f) ||
                           (std::fabs(con - 1.0f) > 0.001f) ||
                           (std::fabs(gam - 1.0f) > 0.001f);
    if ((mode == 0 && !has_color) || !image || extent.width == 0 || extent.height == 0) return;

    VkContext* c = vk();
    if (!c || !c->device) return;

    std::lock_guard lock(g_mu);
    if (!ensure_pipeline_locked(c, format)) return;
    if (!ensure_src_locked(c, extent, format)) return;
    TargetCache* target = get_target_locked(c->device, image, extent, format);
    if (!target) return;

    // Copy swapchain image into g_src_image
    image_barrier(cmd, image,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    image_barrier(cmd, g_src_image,
                  VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  0, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImageCopy region{};
    region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.extent = {extent.width, extent.height, 1};
    vkCmdCopyImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   g_src_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    image_barrier(cmd, g_src_image,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                  VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    image_barrier(cmd, image,
                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

    VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rpbi.renderPass = g_render_pass;
    rpbi.framebuffer = target->fb;
    rpbi.renderArea = {{0, 0}, extent};
    vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport vp{0.0f, 0.0f, (float)extent.width, (float)extent.height, 0.0f, 1.0f};
    VkRect2D sc{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_pipe_layout, 0, 1, &g_desc_set, 0, nullptr);

    PushConstants pc{};
    pc.dst_w = (float)extent.width;
    pc.dst_h = (float)extent.height;
    pc.inv_w = 1.0f / pc.dst_w;
    pc.inv_h = 1.0f / pc.dst_h;
    pc.intensity = g_intensity.load(std::memory_order_relaxed);
    pc.mode = mode;
    pc.saturation = sat;
    pc.contrast = con;
    pc.gamma = gam;
    pc.pad = 0.0f;
    vkCmdPushConstants(cmd, g_pipe_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    image_barrier(cmd, image,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
}

void shutdown() {
    VkContext* c = vk();
    if (!c || !c->device) return;
    std::lock_guard lock(g_mu);
    destroy_pipeline_locked(c->device);
}

}  // namespace nvn::postprocess
