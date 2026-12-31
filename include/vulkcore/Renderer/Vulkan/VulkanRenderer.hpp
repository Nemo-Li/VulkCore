#pragma once

#include "vulkcore/Renderer/Vulkan/SubmissionTracker.hpp"
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include "vulkcore/Core/Config.hpp"
#include "vulkcore/Renderer/Buffer.hpp"
#include "vulkcore/Renderer/SwapChain.hpp"
#include "vulkcore/Renderer/Texture.hpp"
#include "vulkcore/Renderer/VulkanContext.hpp"
#include "vulkcore/Renderer/SceneEffects.hpp"
#include "vulkcore/Renderer/ShadowReceiver.hpp"
#include "vulkcore/Runtime/FrameCoordinator.hpp"
#include "vulkcore/Render/FramePlan.hpp"

namespace VulkCore {

class HdrComposition;
class RealtimeEffect;
struct SceneRenderTarget {
    VkImage colorImage = VK_NULL_HANDLE;
    VkDeviceMemory colorMemory = VK_NULL_HANDLE;
    VkImageView colorImageView = VK_NULL_HANDLE;
    VkSampler colorSampler = VK_NULL_HANDLE;
    VkImage depthImage = VK_NULL_HANDLE;
    VkDeviceMemory depthMemory = VK_NULL_HANDLE;
    VkImageView depthImageView = VK_NULL_HANDLE;
    VkSampler depthSampler = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
};

struct PreviewResources {
        std::unique_ptr<Buffer> indices;
        std::unique_ptr<Texture> fallback;
        std::array<std::unique_ptr<Buffer>, kMaxFramesInFlight> vertices, uniforms;
        std::vector<std::array<std::unique_ptr<Texture>, 4>> textures;
        VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
        std::vector<VkDescriptorSet> descriptorSets;
        std::array<SceneRenderTarget, kMaxFramesInFlight> targets;
};

struct FrameScheduler {
    const FrameMetrics& enableMetrics();
    std::optional<FrameMetrics> metrics;
    VkQueryPool timestamps = VK_NULL_HANDLE;
    double tickMs = 0;
    std::uint64_t timestampMask = 0;
    std::array<bool, kMaxFramesInFlight> recorded{};

    SubmissionTracker submissions;
    std::unique_ptr<VulkanContext> context_;
    std::unique_ptr<SwapChain> swapChain_;
    std::vector<VkCommandBuffer> commandBuffers_;
    std::vector<VkSemaphore> imageAvailableSemaphores_;
    std::vector<VkSemaphore> renderFinishedSemaphores_;
    std::vector<VkFence> inFlightFences_;
    uint32_t currentFrame_ = 0;
    bool framebufferResized_ = false;
    void createCommandBuffers();
    void createSyncObjects();
    void recreatePresentSemaphores();
    std::optional<PresentStatus> acquire(FrameTicket& ticket);
    PresentStatus present(const FrameTicket& ticket);
    void releaseSync();
};

inline constexpr std::size_t kSunShadowCascadeCount = 3;

struct TargetSet {
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkRenderPass directSdrRenderPass_ = VK_NULL_HANDLE;
    VkRenderPass sceneRenderPass_ = VK_NULL_HANDLE;
    VkRenderPass sceneLoadPass_ = VK_NULL_HANDLE;
    std::unique_ptr<HdrComposition> hdrComposition_;
    std::vector<SceneRenderTarget> sceneRenderTargets_;
    struct SunShadowTarget {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
    };
    std::array<SunShadowTarget, kMaxFramesInFlight> sunShadowTargets_;
    std::array<glm::mat4, kSunShadowCascadeCount> sunShadowClipFromWorld_{};
    VkRenderPass sunShadowRenderPass_ = VK_NULL_HANDLE;
    VkSampler sunShadowSampler_ = VK_NULL_HANDLE;
    VkPipeline sunShadowParticlePipeline_ = VK_NULL_HANDLE;
    std::uint32_t sunShadowTileSize_ = 0;
    std::array<UniformBufferObject, kSunShadowCascadeCount> shadowViews{};
    std::array<ShadowReceiver, kSunShadowCascadeCount> shadowReceivers{};
    bool sunShadowsActive_ = false;
};

struct SkinningResources;
struct MeshBuffers {
    std::vector<std::unique_ptr<Buffer>> vertices;
    std::unique_ptr<Buffer> indices;
    std::unique_ptr<Buffer> residentVertices;
    std::shared_ptr<SkinningResources> skinning;
};

struct UploadCache {
    MeshBuffers candidate;
    struct RetiredMesh {
        std::uint64_t lastSubmission;
        MeshBuffers buffers;
    };
    std::vector<RetiredMesh> retired;
    struct RoadFrameBuffer {
        std::unique_ptr<Buffer> buffer;
        std::uint64_t revision = 0;
    };
    std::array<RoadFrameBuffer, kMaxFramesInFlight> roadFrameBuffers_;
    struct GrassLodSpan {
        std::uint32_t firstInstance = 0;
        std::uint32_t instanceCount = 0;
    };
    struct GrassCullUniforms {
        glm::mat4 model{1.0f};
        glm::mat4 view{1.0f};
        std::array<glm::vec4, 6> frustumPlanes{};
        glm::vec4 cameraPosition{0.0f};
        glm::vec4 screenParams{0.0f};
        std::array<glm::vec4, kGrassLodSlotCount> lodFades{};
        std::array<glm::uvec4, kGrassLodSlotCount> lodRanges{};
        glm::uvec4 meta{0u};
    };
    static_assert(sizeof(GrassInstance) == 56, "GrassInstance must stay 56 bytes to match std430 GpuGrassInstance");
    static_assert(sizeof(GrassCullUniforms) == 496, "GrassCullUniforms must match std140 CullParams");
    struct GrassFrameBuffer {
        std::unique_ptr<Buffer> details;
        std::uint64_t detailRevision = 0;
        std::unique_ptr<Buffer> source;
        std::unique_ptr<Buffer> compacted;
        std::unique_ptr<Buffer> staging;
        std::unique_ptr<Buffer> indirect;
        std::unique_ptr<Buffer> cullUniform;
        VkDescriptorSet cullDescriptorSet = VK_NULL_HANDLE;
        std::uint64_t stagedRevision = 0;
        std::uint64_t uploadedRevision = 0;
        VkDeviceSize pendingUploadBytes = 0;
        std::uint32_t totalInstances = 0;
        std::array<GrassLodSpan, kGrassLodSlotCount> lodSpans{};
        bool lodSpansContiguous = false;
        bool lastFrameComputeActive = false;
        std::array<bool, kGrassLodSlotCount> lastFrameActiveLods{};
        std::uint32_t lastFrameIndirectDrawCalls = 0;
    };
    std::array<GrassFrameBuffer, kMaxFramesInFlight> grassFrameBuffers_;
    std::unique_ptr<Buffer> grassIndexBuffer_;
    std::unique_ptr<Buffer> grassIndirectReadbackBuffer_;
    std::array<std::unique_ptr<Buffer>, kMaxFramesInFlight> playerAfterimageBuffers_;
    std::array<std::unique_ptr<Buffer>, kMaxFramesInFlight> sliceBuffers;
    std::array<std::uint64_t, kMaxFramesInFlight> sliceRevision{};
    // Per-slot staging for animated ranges, or full vertex buffers on the host fallback.
    std::vector<std::unique_ptr<Buffer>> vertexBuffers_;
    std::unique_ptr<Buffer> indexBuffer_;
    std::unique_ptr<Buffer> residentVertices;
    std::shared_ptr<SkinningResources> skinning;
    std::vector<VkBufferCopy> vertexCopies;
    std::vector<std::unique_ptr<Buffer>> particleVertexBuffers_;
    std::vector<std::unique_ptr<Buffer>> boundingBoxVertexBuffers_;
    std::vector<std::unique_ptr<Texture>> materialTextures_;
    std::vector<std::unique_ptr<Texture>> normalTextures_;
    std::vector<std::unique_ptr<Texture>> specularTextures_;
    std::vector<std::unique_ptr<Texture>> alphaMaskTextures_;
    std::unique_ptr<Texture> terrainAlbedoLayers_;
    std::unique_ptr<Texture> terrainMaterialMaps_;
    std::unique_ptr<Texture> terrainWaterPalette_;
    std::unique_ptr<Texture> terrainWaterWaves_;
    std::unique_ptr<Texture> terrainMacroAlbedo_;
    std::unique_ptr<Texture> terrainRockCoverage_;
    std::unique_ptr<Texture> fallbackTerrainLayers_;
    glm::ivec3 terrainRoadMaterialLayers_{-1};
    glm::ivec3 terrainMeadowRockLayers_{-1};
    std::unordered_map<std::uint32_t, std::unique_ptr<Texture>> particleTextures_;
    std::unique_ptr<Texture> skyboxTexture_;
    std::unique_ptr<Texture> skyCloudFields_;
    struct TerrainGrassResources {
        std::unique_ptr<Texture> bladeAlbedo;
        std::unique_ptr<Texture> crossAlbedo;
        std::unique_ptr<Texture> specular;
        std::unique_ptr<Texture> groundCover;
        std::unique_ptr<Texture> details;
    } terrainGrass_;
    std::unique_ptr<Texture> fallbackTexture_;
    std::unique_ptr<Texture> fallbackNormalTexture_;
    std::vector<std::unique_ptr<Buffer>> uniformBuffers_;
    std::unique_ptr<Buffer> screenshotBuffer_;
    VkDeviceSize screenshotBufferSize_ = 0;
    std::uint32_t uniformSliceStride_ = 0;
};

// Runtime integrations are synchronous and never retain a command buffer.
struct FrameHooks {
    std::function<void(VkCommandBuffer)> overlay;
    std::function<void()> beforeResize;
    std::function<void(std::uint32_t)> afterResize;
    PreviewResources* preview = nullptr;
};

struct FrameOptions {
    std::vector<RealtimeEffect*> effects;
    HdrSettings hdr;
    bool afterBloom = false;
    bool skybox = false;
    std::uint32_t postEffect = 0;
    float strength = 0, parameter = 0, splitPosition = 0;
    bool split = false;
    std::filesystem::path output;
};

class VulkanRenderer {
public:
    VulkanRenderer();
    ~VulkanRenderer();
    VulkanRenderer(const VulkanRenderer&) = delete;
    VulkanRenderer& operator=(const VulkanRenderer&) = delete;

    FrameScheduler frames;
    TargetSet targets;
    UploadCache uploads;
    std::size_t materialSlots = 0;
    std::uint32_t particleCapacity = 0;
    FrameHooks hooks;
    FrameOptions options;
    bool usesRoadMesh = false;
    bool legacyTerrain = false;
    std::uint64_t swapchainGeneration = 0;
    void initialize(Window* window);
    void configureHdrComposition(const HdrSettings& settings, bool realtimePost);
    void collectRetiredMeshes();
    void uploadVertexSlot(std::size_t slot, std::span<const Vertex> vertices, bool preferDeviceLocal = true);
    void recordVertexUpdates(VkCommandBuffer commandBuffer) const;
    void prepareSkinning(const MeshData& mesh);
    bool canSkin(const SkeletalAnimationInstance& instance) const;
    void recordSkinning(VkCommandBuffer commands, const RenderPacket& packet);
    void prepareReadback(bool diagnostics);
    FramePlan plan(const RenderPacket& packet, bool capture) const;
    PresentStatus submitFrame(const FrameTicket&, const RenderPacket&, const FramePlan&);
    void recordGrassCull(VkCommandBuffer commandBuffer, const RenderPacket&, bool compute);
    void recordLoading(VkCommandBuffer commandBuffer, uint32_t imageIndex, bool captureScreenshot);
    void recordShadowAtlas(VkCommandBuffer commandBuffer, const std::function<void(std::uint32_t)>& draw);
    void uploadEffects();
    void drawRealtimeEffects(VkCommandBuffer, bool hdr);
    unsigned drawRealtimePost(VkCommandBuffer, unsigned source, bool afterBloom);
    void uploadPreview(PreviewResources&, const MeshData&);
    void releasePreview(PreviewResources&);
    void uploadFrame(const RenderPacket&);
    void recordResourcePreview(VkCommandBuffer commandBuffer, const PreviewPacket&);
    void uploadGrass(const RenderPacket&);
    void createBoundingBoxPipeline();
    void createParticlePipelines();
    void createGrassComputePipeline();
    void destroyGrassComputeResources();
    void updateGrassCullDescriptorSet(std::uint32_t frameIndex);
    void logGrassCullDiagnostics(std::uint32_t frameIndex) const;
    void createPostProcessPipeline();
    VkPipeline createSkyboxPipeline(VkRenderPass pass);
    VkPipeline createParticlePipeline(bool additiveBlending, VkRenderPass pass);
    void createBoundingBoxBuffers(std::size_t bytes);
    void createParticleBuffer(std::size_t capacity);
    ShaderConfiguration replaceShader(ShaderStage stage, const std::string& name,
        std::string_view family, std::optional<std::uint32_t> materialIndex,
        const std::vector<MaterialData>& materials, const std::vector<char>& code,
        const std::string& casterName, const std::vector<char>& casterCode,
        const std::function<void()>& publish);
    void releaseParticle(std::uint32_t nodeId);
    void createParticleDescriptorSets(std::uint32_t nodeId);
    void updateParticleTextureDescriptors(std::uint32_t nodeId);
    void createRenderPass();
    void createSceneRenderResources();
    void destroySceneRenderResources();
    void createSunShadowResources();
    void destroySunShadowResources();
    VkDescriptorImageInfo sunShadowImageInfo(std::uint32_t frame) const;
    VkPipeline sunShadowPipelineForMaterial(const MaterialData& material);
    void createSceneRenderTarget(SceneRenderTarget& target, VkExtent2D extent, bool sampleDepth);
    void destroySceneRenderTarget(SceneRenderTarget& target);
    void createDescriptorSetLayout();
    void createGraphicsPipeline();
    void commitMesh(std::span<const std::uint32_t> indices);
    void clearMaterialResources();
    void createUniformBuffers();
    void createDescriptorPool(std::size_t count, std::uint32_t maxSystems);
    void createDescriptorSets(std::span<const MaterialData> materials);
    void bindRoadIndex(std::uint32_t frame, std::size_t materialCount);
    void uploadRoadIndex(const RenderPacket&);
    void discoverShaderBinaries();
    VkShaderModule shaderModule(const std::string& shaderName);
    VkPipeline createMaterialGraphicsPipeline(
        const ShaderConfiguration& configuration,
        const MaterialData& material,
        VkRenderPass pass,
        VkCullModeFlags cullMode, bool paintedVariant = false
    );
    VkPipeline graphicsPipelineForMaterial(
        const MaterialData& material, bool hdr, VkCullModeFlags cullMode, bool paintedBlades = false
    );
    // Live shader edits use the two independent passes until the next build.
    bool sharedSnapshotEnabled_ = true;
    VkPipeline sharedSnapshotPipeline(const MaterialData& material, bool paintedTerrain);
    VkPipeline computePipelineForMaterial(const MaterialData& material);
    std::string graphicsPipelineKey(
        const ShaderConfiguration& configuration,
        const MaterialData& material, bool hdr, VkCullModeFlags cullMode
    ) const;
    void recordLegacySceneTransfer(VkCommandBuffer commandBuffer, uint32_t imageIndex);
    void recordCommandBuffer(
        VkCommandBuffer commandBuffer,
        uint32_t imageIndex,
        bool captureScreenshot,
        const RenderPacket& packet, const FramePlan& plan
    );
    void ensureScreenshotBuffer();
    void recordScreenshotCopy(VkCommandBuffer commandBuffer, uint32_t imageIndex);
    void saveScreenshot(const std::filesystem::path& output);
    void recreateSwapChain();

    VkShaderModule createShaderModule(const std::vector<char>& code) const;
    void updateSceneTextureDescriptors();
    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline_ = VK_NULL_HANDLE;
    VkPipeline boundingBoxPipeline_ = VK_NULL_HANDLE;
    VkPipeline particleAlphaPipeline_ = VK_NULL_HANDLE;
    VkPipeline particleAdditivePipeline_ = VK_NULL_HANDLE;
    VkPipeline postProcessPipeline_ = VK_NULL_HANDLE;
    VkPipeline skyboxPipeline_ = VK_NULL_HANDLE;
    VkPipeline hdrSkyboxPipeline_ = VK_NULL_HANDLE;
    VkPipeline hdrParticleAlphaPipeline_ = VK_NULL_HANDLE;
    VkPipeline hdrParticleAdditivePipeline_ = VK_NULL_HANDLE;
    std::array<std::vector<std::string>, kShaderStageCount> availableShaders_;
    std::unordered_map<std::string, VkShaderModule> shaderModules_;
    std::unordered_map<std::string, VkPipeline> nodeGraphicsPipelines_;
    std::unordered_map<std::string, VkPipeline> nodeComputePipelines_;
    std::unordered_set<std::string> failedNodeGraphicsPipelineKeys_;
    std::unordered_set<std::string> failedNodeComputePipelineKeys_;
    VkDescriptorSetLayout grassCullDescriptorSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool grassCullDescriptorPool_ = VK_NULL_HANDLE;
    VkPipelineLayout grassCullPipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline grassCullPipeline_ = VK_NULL_HANDLE;
    bool grassComputeEnabled_ = false;
    std::uint64_t screenshotSequence_ = 0;
    std::string screenshotStatus_ = "F12: Save the current frame";
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> descriptorSets_;
    std::vector<VkDescriptorSet> skyboxDescriptorSets_;
    std::unordered_map<std::uint32_t, std::array<VkDescriptorSet, kMaxFramesInFlight>>
        particleDescriptorSets_;
};

} // namespace VulkCore
