#include "app/splash_layer.h"

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_impl_vulkan.h>

#include "assets/png_read.h"
#include "assets/texture.h"
#include "core/log.h"
#include "render/vk_util.h"

namespace hailstone::app {

SplashLayer::SplashLayer(render::VkContext& vk, const std::filesystem::path& shader_dir)
    : vk_(vk), device_(vk.device()), allocator_(vk.allocator()) {
    try {
        create(shader_dir);
        usable_ = true;
    } catch (const std::exception& e) {
        log::warn("splash: no animation ({}); the picture is drawn as it is", e.what());
    }
}

void SplashLayer::create(const std::filesystem::path& shader_dir) {
    using render::vk_check;
    const render::VkContext& vk = vk_;
    // Sets 0 and 1 must be defined as ImGui's are (since 1.92.8 a sampled image, and a sampler of its own, each
    // at binding 0, fragment stage) and its push constants as its own (the vertex stage's scale and translate),
    // or the image and sampler its draw commands bind would not fit our pipeline - the name plates' arrangement
    // (app/nameplate_layer.cpp). Set 2 is ours (the flow and the masks), and a second push range after ImGui's
    // carries the loop's phase to the fragment stage.
    VkDescriptorSetLayoutBinding image{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 1;
    li.pBindings = &image;
    vk_check(vkCreateDescriptorSetLayout(device_, &li, nullptr, &image_layout_), "vkCreateDescriptorSetLayout (splash image)");
    image.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    vk_check(vkCreateDescriptorSetLayout(device_, &li, nullptr, &sampler_layout_), "vkCreateDescriptorSetLayout (splash sampler)");
    VkDescriptorSetLayoutBinding ours[2] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    li.bindingCount = 2;
    li.pBindings = ours;
    vk_check(vkCreateDescriptorSetLayout(device_, &li, nullptr, &set_layout_), "vkCreateDescriptorSetLayout (splash data)");

    VkPushConstantRange push[2] = {{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float) * 4},
                                   {VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(float) * 4, sizeof(float) * 4}};
    VkDescriptorSetLayout sets[3] = {image_layout_, sampler_layout_, set_layout_};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 3;
    pl.pSetLayouts = sets;
    pl.pushConstantRangeCount = 2;
    pl.pPushConstantRanges = push;
    vk_check(vkCreatePipelineLayout(device_, &pl, nullptr, &layout_), "vkCreatePipelineLayout (splash)");

    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 1;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    vk_check(vkCreateDescriptorPool(device_, &pi, nullptr, &pool_), "vkCreateDescriptorPool (splash)");
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &set_layout_;
    vk_check(vkAllocateDescriptorSets(device_, &ai, &set_), "vkAllocateDescriptorSets (splash)");

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.0f;
    vk_check(vkCreateSampler(device_, &si, nullptr, &sampler_), "vkCreateSampler (splash)");

    // The pipeline: ImGui's (its vertices, blending, dynamic viewport and scissor, the swapchain's format, no
    // depth attachment) with our fragment shader, as the name plates'.
    VkShaderModule vert = render::create_shader_module(device_, shader_dir / "splash.vert.spv");
    VkShaderModule frag = render::create_shader_module(device_, shader_dir / "splash.frag.spv");
    VkPipelineShaderStageCreateInfo stages[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr}};
    VkVertexInputBindingDescription binding{0, sizeof(ImDrawVert), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attributes[3] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(ImDrawVert, pos))},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, static_cast<std::uint32_t>(offsetof(ImDrawVert, uv))},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, static_cast<std::uint32_t>(offsetof(ImDrawVert, col))}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = attributes;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;
    VkDynamicState dynamic[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dynamic;
    const VkFormat format = vk.color_format();
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo pc{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pc.pNext = &rendering;
    pc.stageCount = 2;
    pc.pStages = stages;
    pc.pVertexInputState = &vi;
    pc.pInputAssemblyState = &ia;
    pc.pViewportState = &vp;
    pc.pRasterizationState = &rs;
    pc.pMultisampleState = &ms;
    pc.pColorBlendState = &cb;
    pc.pDynamicState = &dyn;
    pc.layout = layout_;
    const VkResult r = vkCreateGraphicsPipelines(device_, vk.pipeline_cache(), 1, &pc, nullptr, &pipeline_);
    vkDestroyShaderModule(device_, vert, nullptr);
    vkDestroyShaderModule(device_, frag, nullptr);
    vk_check(r, "vkCreateGraphicsPipelines (splash)");
}

SplashLayer::~SplashLayer() {
    vk_.wait_idle();
    flow_.destroy(device_, allocator_);
    masks_.destroy(device_, allocator_);
    if (pipeline_) vkDestroyPipeline(device_, pipeline_, nullptr);
    if (layout_) vkDestroyPipelineLayout(device_, layout_, nullptr);
    if (pool_) vkDestroyDescriptorPool(device_, pool_, nullptr);
    if (set_layout_) vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
    if (sampler_layout_) vkDestroyDescriptorSetLayout(device_, sampler_layout_, nullptr);
    if (image_layout_) vkDestroyDescriptorSetLayout(device_, image_layout_, nullptr);
    if (sampler_) vkDestroySampler(device_, sampler_, nullptr);
}

bool SplashLayer::load_texture(const std::filesystem::path& file, render::Texture& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string error;
    auto image = assets::decode_png(std::as_bytes(std::span(bytes)), &error);
    if (!image) {
        log::warn("splash: {}: {}", file.string(), error);
        return false;
    }
    assets::Image rgba = assets::to_rgba8(*image);
    rgba.mips.resize(1);
    render::UploadBatch batch(vk_);
    out = batch.texture(rgba);
    batch.submit();
    return out.view != VK_NULL_HANDLE;
}

bool SplashLayer::load(const ui::SplashSidecars& sidecars) {
    render::Texture flow, masks;
    if (!load_texture(sidecars.flow, flow) || !load_texture(sidecars.masks, masks)) {
        flow.destroy(device_, allocator_);
        masks.destroy(device_, allocator_);
        return false;
    }
    // One descriptor set serves every frame, so replacing its textures waits for the frames that may read it;
    // a splash's data changes only when its folder does (at a login), never in the middle of a screen.
    if (flow_.image) vk_.wait_idle();
    flow_.destroy(device_, allocator_);
    masks_.destroy(device_, allocator_);
    flow_ = std::move(flow);
    masks_ = std::move(masks);
    VkDescriptorImageInfo images[2] = {{sampler_, flow_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {sampler_, masks_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
    VkWriteDescriptorSet writes[2]{};
    for (std::uint32_t i = 0; i < 2; ++i) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set_;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
    return true;
}

const ui::SplashFx* SplashLayer::fx_for(const ui::SplashSidecars& sidecars) {
    if (!usable_) return nullptr;
    if (const std::string key = sidecars.flow.string(); key != loaded_) {
        loaded_ = key;
        failed_ = !load(sidecars);
        if (failed_) log::warn("splash: no animation data beside {}; the picture is drawn as it is", key);
    }
    return failed_ ? nullptr : &fx_;
}

void SplashLayer::begin(void* user, ImDrawList* list, float phase, float texel_u, float texel_v) {
    Callback data{static_cast<SplashLayer*>(user), phase, texel_u, texel_v};
    list->AddCallback(&SplashLayer::bind, &data, sizeof(data)); // ImGui keeps a copy of the data
}

void SplashLayer::end(void*, ImDrawList* list) {
    list->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr); // ImGui's own pipeline again
}

void SplashLayer::bind(const ImDrawList*, const ImDrawCmd* cmd) {
    const auto* data = static_cast<const Callback*>(cmd->UserCallbackData);
    const auto* rs = static_cast<const ImGui_ImplVulkan_RenderState*>(ImGui::GetPlatformIO().Renderer_RenderState);
    SplashLayer& l = *data->layer;
    vkCmdBindPipeline(rs->CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, l.pipeline_);
    vkCmdBindDescriptorSets(rs->CommandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, l.layout_, 2, 1, &l.set_, 0, nullptr);
    const float params[4] = {data->phase, data->texel_u, data->texel_v, 0.0f};
    vkCmdPushConstants(rs->CommandBuffer, l.layout_, VK_SHADER_STAGE_FRAGMENT_BIT,
                       static_cast<std::uint32_t>(sizeof(float) * 4), static_cast<std::uint32_t>(sizeof(params)),
                       params);
}

} // namespace hailstone::app
