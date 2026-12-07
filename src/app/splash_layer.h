#pragma once

// Draws the shipped splash (ui/screen_pictures.h) through its cinemagraph shader (shaders/splash.frag): the
// painting's own pixels move - its waterfalls flow, its smoke and clouds drift, its lit windows flicker - and
// nothing is drawn over it. As with the name plates (app/nameplate_layer.h), ImGui has no shader of ours, so
// the picture's AddImage runs through a pipeline of ours that fits ImGui's vertices, bound by draw callbacks
// for that one draw; the animation's parameters ride in fragment push constants after ImGui's own vertex ones,
// and its data (the flow and the masks, tools/gen_splash_flow.py) in a descriptor set of ours (set 2, after
// ImGui's image and sampler). When the pipeline or the data cannot be made the log says so and the picture is
// drawn plain.

#include <filesystem>
#include <string>

#include "render/gpu.h"
#include "render/vk_context.h"
#include "ui/screen_pictures.h"

struct ImDrawCmd;
struct ImDrawList;

namespace hailstone::app {

class SplashLayer {
public:
    SplashLayer(render::VkContext& vk, const std::filesystem::path& shader_dir);
    ~SplashLayer();
    SplashLayer(const SplashLayer&) = delete;
    SplashLayer& operator=(const SplashLayer&) = delete;

    // The draw hooks for a splash with this animation data, loading it the first time (and again only if the
    // folder changes); null when the pipeline or the data is missing, so the picture is drawn as it is.
    const ui::SplashFx* fx_for(const ui::SplashSidecars& sidecars);

private:
    struct Callback {
        SplashLayer* layer;
        float phase, texel_u, texel_v;
    };
    static void begin(void* user, ImDrawList* list, float phase, float texel_u, float texel_v);
    static void end(void* user, ImDrawList* list);
    static void bind(const ImDrawList*, const ImDrawCmd* cmd);
    void create(const std::filesystem::path& shader_dir);
    bool load(const ui::SplashSidecars& sidecars);
    bool load_texture(const std::filesystem::path& file, render::Texture& out);

    render::VkContext& vk_;
    VkDevice device_;
    VmaAllocator allocator_;
    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;     // set 2: the flow and the masks
    VkDescriptorSetLayout image_layout_ = VK_NULL_HANDLE;   // set 0, as ImGui's: its image
    VkDescriptorSetLayout sampler_layout_ = VK_NULL_HANDLE; // set 1, as ImGui's: the sampler it binds
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE; // the flow's and masks' (the picture's is ImGui's own)
    render::Texture flow_, masks_;
    bool usable_ = false;     // the pipeline was made
    std::string loaded_;      // the flow file the textures came from ("" and failed_: this folder has none)
    bool failed_ = false;
    ui::SplashFx fx_{this, &SplashLayer::begin, &SplashLayer::end};
};

} // namespace hailstone::app
