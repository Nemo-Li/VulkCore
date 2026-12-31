#pragma once

#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include <stdexcept>
#include <unordered_set>

namespace VulkCore {
namespace effect_detail {

constexpr unsigned kParameters = 96;
constexpr unsigned kTrackCount = 26;
constexpr unsigned kCustomStart = 40;
constexpr unsigned kMaximumEffects = 32;
constexpr auto kHostMemory = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr auto kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
enum Kind : unsigned { Particles, Mesh, Ribbon, Light, Post };
enum Flags : unsigned { Additive = 1, DepthWrite = 2, Wireframe = 4, AfterBloom = 8, OpaqueInput = 16 };
enum Track : unsigned {
    Px, Py, Pz, Rx, Ry, Rz, Sx, Sy, Sz, Intensity, Opacity,
    Speed, Gravity, Drag, Turbulence, Size, Stretch, RotationSpeed,
    Radius, Width, Height, RibbonWidth, RibbonRadius, LightIntensity, PostStrength, PostRadius
};
static_assert(PostRadius + 1 == kTrackCount);

inline void require(bool value, const char* message = "Invalid VulkCore realtime effect package.") {
    if (!value) throw std::runtime_error(message);
}
struct Curve {
    float base = 0.0f;
    unsigned mode = 0;
    std::vector<glm::vec2> keys;
    float at(float time) const {
        if (keys.empty()) return base;
        const auto end = std::lower_bound(keys.begin(), keys.end(), time,
            [](glm::vec2 key, float t) { return key.x < t; });
        if (end == keys.begin()) return end->y;
        if (end == keys.end()) return keys.back().y;
        const auto start = end - 1;
        if (mode == 1) return start->y;
        float t = (time - start->x) / (end->x - start->x);
        if (mode == 2) t = t * t * (3.0f - 2.0f * t);
        return glm::mix(start->y, end->y, t);
    }
};

struct EffectVertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
};
struct LayerUniform {
    glm::mat4 model{1.0f};
    std::array<float, kParameters> values{};
    std::array<glm::vec4, 128> life{};
};
static_assert(sizeof(EffectVertex) == 8 * sizeof(float));
static_assert(sizeof(LayerUniform) == (16 + kParameters + 128 * 4) * sizeof(float));

struct LayerFrame {
    VkDescriptorSet set = VK_NULL_HANDLE;
    std::unique_ptr<Buffer> uniform;
    std::unique_ptr<Buffer> ribbon;
    bool active = false;
};
struct Layer {
    unsigned kind{}, flags{}, shape{}, path{}, segments{};
    bool horizontal{};
    float start{}, duration{}, softness{}, style{}, continuous{}, cycle{}, emissionWindow{};
    float ribbonHeight{}, turns{}, speed{}, tail{}, jitter{}, salt{}, lightDistance{}, lightDecay{};
    glm::vec3 tint{}, secondary{};
    std::array<unsigned, 5> textures{};
    std::array<Curve, kTrackCount + kParameters> tracks;
    std::vector<unsigned> animatedCustom;
    LayerUniform uniforms;
    std::array<VkShaderModule, 2> modules{};
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::unique_ptr<Buffer> geometry, indices, particles;
    std::vector<EffectVertex> ribbonVertices;
    std::array<LayerFrame, kMaxFramesInFlight> frames;
    unsigned indexCount = 0, instanceCount = 1;
};

} // namespace effect_detail

class RealtimeEffect {
public:
    RealtimeEffect(VulkanContext& context, std::filesystem::path source) : path(std::move(source)), context_(context) {}
    ~RealtimeEffect();
    void load();
    bool hasPost() const;
    void destroyPipelines();
    void preparePipelines(VkRenderPass geometryPass, VkRenderPass postPass);
    void draw(VkCommandBuffer commands, effect_detail::Layer& layer, std::size_t frameIndex, VkBuffer scene,
              const VkDescriptorImageInfo& depth, const VkDescriptorImageInfo& color,
              const Texture& white) const;
    std::filesystem::path path;
    std::string name;
    // Older exports use the default Effects Studio orbit camera.
    glm::vec3 previewPosition{6.0f, 4.1f, 7.6f};
    glm::vec3 previewTarget{0.0f, 1.0f, 0.0f};
    float previewFov = 43.0f;
    float previewAspect = 16.0f / 9.0f;
    float duration = 0, seed = 0, time = 0;
    bool playing = true, loop = false, autoPlay = true, bloom = false;
    float bloomStrength = 0, bloomThreshold = 1, bloomRadius = 0;
    std::optional<glm::vec3> position;
    struct Travel {
        glm::vec3 origin;
        glm::vec3 velocity;
        float yaw;
        float delay;
        std::optional<float> startGround;
        std::unordered_set<std::uint32_t> hitEnemies{};
        bool sword = false;
        bool impacted = false;
    };
    std::optional<Travel> travel;
    std::vector<effect_detail::Layer> layers;
private:
    void createDescriptors();
    VulkanContext& context_;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<std::unique_ptr<Texture>> textures;
};

} // namespace VulkCore
