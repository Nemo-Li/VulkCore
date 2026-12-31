#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include "vulkcore/Renderer/Frustum.hpp"
#include <glm/gtc/matrix_transform.hpp>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::recordLegacySceneTransfer(VkCommandBuffer commandBuffer, uint32_t imageIndex) {
    const auto& sceneTarget = targets.sceneRenderTargets_[frames.currentFrame_];
    const auto extent = frames.swapChain_->extent();
    VkImageMemoryBarrier sceneColorToTransfer{};
    sceneColorToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    sceneColorToTransfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    sceneColorToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    sceneColorToTransfer.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    sceneColorToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sceneColorToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneColorToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneColorToTransfer.image = sceneTarget.colorImage;
    sceneColorToTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sceneColorToTransfer.subresourceRange.levelCount = 1;
    sceneColorToTransfer.subresourceRange.layerCount = 1;

    VkImageMemoryBarrier sceneDepthToTransfer{};
    sceneDepthToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    sceneDepthToTransfer.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    sceneDepthToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    sceneDepthToTransfer.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    sceneDepthToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sceneDepthToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneDepthToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneDepthToTransfer.image = sceneTarget.depthImage;
    sceneDepthToTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    sceneDepthToTransfer.subresourceRange.levelCount = 1;
    sceneDepthToTransfer.subresourceRange.layerCount = 1;

    vkCmdPipelineBarrier(
        commandBuffer,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        2,
        std::array<VkImageMemoryBarrier, 2>{sceneColorToTransfer, sceneDepthToTransfer}.data()
    );

    VkImageMemoryBarrier swapColorToTransfer{};
    swapColorToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    swapColorToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    swapColorToTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    swapColorToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    swapColorToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapColorToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapColorToTransfer.image = frames.swapChain_->image(imageIndex);
    swapColorToTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    swapColorToTransfer.subresourceRange.levelCount = 1;
    swapColorToTransfer.subresourceRange.layerCount = 1;

    VkImageMemoryBarrier swapDepthToTransfer{};
    swapDepthToTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    swapDepthToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    swapDepthToTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    swapDepthToTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    swapDepthToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapDepthToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapDepthToTransfer.image = frames.swapChain_->depthImage(imageIndex);
    swapDepthToTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    swapDepthToTransfer.subresourceRange.levelCount = 1;
    swapDepthToTransfer.subresourceRange.layerCount = 1;

    vkCmdPipelineBarrier(
        commandBuffer,
        // The swap-chain acquire semaphore is waited at TRANSFER. Chain
        // the destination layout transitions to that wait as well.
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        2,
        std::array<VkImageMemoryBarrier, 2>{swapColorToTransfer, swapDepthToTransfer}.data()
    );

    VkImageCopy colorCopy{};
    colorCopy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    colorCopy.srcSubresource.layerCount = 1;
    colorCopy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    colorCopy.dstSubresource.layerCount = 1;
    colorCopy.extent = {extent.width, extent.height, 1};
    vkCmdCopyImage(
        commandBuffer,
        sceneTarget.colorImage,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        frames.swapChain_->image(imageIndex),
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1,
        &colorCopy
    );

    VkImageCopy depthCopy{};
    depthCopy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    depthCopy.srcSubresource.layerCount = 1;
    depthCopy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    depthCopy.dstSubresource.layerCount = 1;
    depthCopy.extent = {extent.width, extent.height, 1};
    vkCmdCopyImage(
        commandBuffer,
        sceneTarget.depthImage,
        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        frames.swapChain_->depthImage(imageIndex),
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1,
        &depthCopy
    );

    VkImageMemoryBarrier sceneColorToShader{};
    sceneColorToShader.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    sceneColorToShader.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    sceneColorToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    sceneColorToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sceneColorToShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    sceneColorToShader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneColorToShader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneColorToShader.image = sceneTarget.colorImage;
    sceneColorToShader.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    sceneColorToShader.subresourceRange.levelCount = 1;
    sceneColorToShader.subresourceRange.layerCount = 1;

    VkImageMemoryBarrier sceneDepthToShader{};
    sceneDepthToShader.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    sceneDepthToShader.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    sceneDepthToShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    sceneDepthToShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sceneDepthToShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    sceneDepthToShader.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneDepthToShader.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    sceneDepthToShader.image = sceneTarget.depthImage;
    sceneDepthToShader.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    sceneDepthToShader.subresourceRange.levelCount = 1;
    sceneDepthToShader.subresourceRange.layerCount = 1;

    VkImageMemoryBarrier swapColorToAttachment{};
    swapColorToAttachment.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    swapColorToAttachment.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    swapColorToAttachment.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    swapColorToAttachment.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    swapColorToAttachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    swapColorToAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapColorToAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapColorToAttachment.image = frames.swapChain_->image(imageIndex);
    swapColorToAttachment.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    swapColorToAttachment.subresourceRange.levelCount = 1;
    swapColorToAttachment.subresourceRange.layerCount = 1;

    VkImageMemoryBarrier swapDepthToAttachment{};
    swapDepthToAttachment.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    swapDepthToAttachment.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    swapDepthToAttachment.dstAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    swapDepthToAttachment.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    swapDepthToAttachment.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    swapDepthToAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapDepthToAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    swapDepthToAttachment.image = frames.swapChain_->depthImage(imageIndex);
    swapDepthToAttachment.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    swapDepthToAttachment.subresourceRange.levelCount = 1;
    swapDepthToAttachment.subresourceRange.layerCount = 1;

    vkCmdPipelineBarrier(
        commandBuffer,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0,
        0,
        nullptr,
        0,
        nullptr,
        4,
        std::array<VkImageMemoryBarrier, 4>{
            sceneColorToShader,
            sceneDepthToShader,
            swapColorToAttachment,
            swapDepthToAttachment
        }.data()
    );
}

void VulkanRenderer::recordCommandBuffer(
    VkCommandBuffer commandBuffer,
    uint32_t imageIndex,
    bool captureScreenshot,
    const RenderPacket& packet, const FramePlan& plan
) {
    const auto& clipFromScene = packet.clipFromScene;
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS) {
        throw std::runtime_error("failed to begin recording command buffer!");
    }

    const VkExtent2D extent = frames.swapChain_->extent();
    if (plan.path == FramePath::Loading) {
        recordLoading(commandBuffer, imageIndex, plan.readback);
        return;
    }

    const auto query = 2 * frames.currentFrame_;
    if (frames.timestamps) {
        vkCmdResetQueryPool(commandBuffer, frames.timestamps, query, 2);
        vkCmdWriteTimestamp(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, frames.timestamps, query);
    }
    std::uint32_t uniformOffset = 0;
    const uint32_t materialCount = static_cast<uint32_t>(packet.materials.size());

    VkViewport viewport{};
    viewport.width = static_cast<float>(extent.width);
    viewport.height = static_cast<float>(extent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    const VkRect2D scissor{{0, 0}, extent};

    recordVertexUpdates(commandBuffer);
    recordSkinning(commandBuffer, packet);
    const auto& vertices = uploads.residentVertices
        ? uploads.residentVertices : uploads.vertexBuffers_[frames.currentFrame_];
    // Both the clearing and tiled forests keep their prototype and instance
    // records in the scene buffer. The grass pass only rebinds slot zero.
    const VkBuffer buffers[] = {vertices->handle(), vertices->handle()};
    const VkDeviceSize offsets[] = {0, 0};
    vkCmdBindVertexBuffers(commandBuffer, 0, 2, buffers, offsets);
    vkCmdBindIndexBuffer(commandBuffer, uploads.indexBuffer_->handle(), 0, VK_INDEX_TYPE_UINT32);

    const auto bindSceneViewport = [&]() {
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    };

    const auto& opaque = packet.opaque;
    const auto& transparent = packet.transparent;
    const auto& casters = packet.casters;
    const bool needsOpaqueSnapshot = plan.snapshot;
    const bool meadow = packet.camera.terrainStyle.x > 0.5f;
    const bool grassGroundCoverEnabled = packet.grassGroundCoverEnabled;
    const float grassBillboardVisibility = packet.grassBillboardVisibility;
    const auto& activeGrassLods = packet.activeGrassLods;

    auto& grassFrame = uploads.grassFrameBuffers_[frames.currentFrame_];
    const bool hasGrassInstances = grassFrame.totalInstances > 0 && grassFrame.source != nullptr;
    const bool anyActiveGrassLod = std::any_of(
        activeGrassLods.begin(), activeGrassLods.end(), [](bool active) { return active; }
    );
    // Meadow instances encode wrapped tuft offsets, not fixed world roots.
    const bool grassComputeActive = !meadow && grassComputeEnabled_ && hasGrassInstances &&
        grassFrame.compacted != nullptr && grassFrame.indirect != nullptr &&
        grassFrame.cullUniform != nullptr && grassFrame.cullDescriptorSet != VK_NULL_HANDLE &&
        grassFrame.lodSpansContiguous && clipFromScene.has_value() && anyActiveGrassLod;
    std::uint32_t grassIndirectDrawCalls = 0;

    VkPipeline boundPipeline = VK_NULL_HANDLE;
    VkDescriptorSet boundSet = VK_NULL_HANDLE;
    const auto drawPlayerAfterimages = [&](bool hdr) {
        const auto& buffer = uploads.playerAfterimageBuffers_[frames.currentFrame_];
        if (!buffer || std::none_of(packet.afterimages.begin(), packet.afterimages.end(), [](const auto& ghost) {
            return ghost.age < kDashAfterimageFade;
        })) return;

        static const MaterialData material = [] {
            MaterialData result;
            result.name = "Player dash afterimage";
            result.blendMode = MaterialData::BlendMode::AlphaBlend;
            result.depthWrite = false;
            result.shaderConfiguration.shader(ShaderStage::Fragment) = "shader_player_afterimage.frag";
            return result;
        }();
        const VkPipeline pipeline = graphicsPipelineForMaterial(material, hdr, VK_CULL_MODE_NONE);
        if (pipeline == VK_NULL_HANDLE) return;
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const VkDescriptorSet set = descriptorSets_[frames.currentFrame_ * materialCount];
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
            pipelineLayout_, 0, 1, &set, 1, &uniformOffset);
        const VkBuffer vertices = buffer->handle();
        VkDeviceSize offset = 0;
        for (const PlayerAfterimage& ghost : packet.afterimages) {
            if (ghost.age >= kDashAfterimageFade) continue;
            vkCmdBindVertexBuffers(commandBuffer, 0, 1, &vertices, &offset);
            MaterialPushConstants constants{};
            constants.baseColor = glm::vec4(0.0f, 1.25f, 1.25f, 50.0f / 255.0f);
            const float remaining = 1.0f - ghost.age / kDashAfterimageFade;
            constants.opacity = remaining * remaining;
            const auto baseVertex = -static_cast<std::int32_t>(ghost.firstVertex);
            for (const auto& part : ghost.parts) {
                constants.nodeTransform = part.transform;
                vkCmdPushConstants(commandBuffer, pipelineLayout_, kMaterialPushConstantStageFlags,
                    0, sizeof(constants), &constants);
                vkCmdDrawIndexed(commandBuffer, part.indices.indexCount, 1, part.indices.firstIndex, baseVertex, 0);
            }
            offset += sizeof(Vertex) * ghost.vertices.size();
        }
        vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
        boundPipeline = VK_NULL_HANDLE;
        boundSet = VK_NULL_HANDLE;
    };

    // The material table is immutable for one packet. Resolve each pipeline
    // variant at most once, without retaining handles across reloads or resize.
    struct MaterialPipelines {
        std::optional<VkPipeline> shadow, shared;
        std::optional<VkPipeline> blades[2][2];
        std::optional<VkPipeline> color[2][2]; // SDR/HDR, first face/second face
    };
    std::vector<MaterialPipelines> pipelines(materialCount);
    std::optional<MaterialPushConstants> lastConstants;
    bool drawingShared = false;
    bool usingDetailBuffer = false;
    const auto drawPart = [&](const DrawItem& item, bool hdr, int cascade = -1) {
        const bool shadow = cascade >= 0;
        const std::uint32_t materialIndex = item.materialIndex;
        const MaterialData& material = packet.materials[materialIndex];
        const auto& shaders = material.shaderConfiguration;
        const auto& nodeTransform = item.transform;
        if (shadow && item.bounds) {
            const auto& box = *item.bounds;
            if (targets.shadowReceivers[cascade].outside(nodeTransform, box.minimum, box.maximum) ||
                isOutsideVulkanFrustum(targets.sunShadowClipFromWorld_[cascade] * nodeTransform,
                                       box.minimum, box.maximum)) return;
        }
        const VkDescriptorSet set = descriptorSets_[frames.currentFrame_ * materialCount + materialIndex];
        if (set != boundSet) {
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipelineLayout_, 0, 1, &set, 1, &uniformOffset);
            boundSet = set;
        }

        MaterialPushConstants materialPushConstants{};
        materialPushConstants.nodeTransform = nodeTransform;
        materialPushConstants.baseColor = material.baseColor;
        if (item.highlighted && !shadow) {
            materialPushConstants.baseColor = glm::vec4(
                glm::mix(glm::vec3(material.baseColor), glm::vec3(2.0f, 1.15f, 0.12f), 0.65f),
                material.baseColor.a);
        }
        if (shaders.shader(ShaderStage::Vertex) == "field_foliage.vert") {
            materialPushConstants.baseColor.w = item.foliageWidth;
        }
        materialPushConstants.textureFlags =
            (uploads.materialTextures_[materialIndex] != nullptr ? 1u : 0u) |
            (uploads.normalTextures_[materialIndex] != nullptr ? 2u : 0u) |
            (uploads.specularTextures_[materialIndex] != nullptr ? 4u : 0u);
        if (item.nodeId >= kWaterChunkNodeBase && item.nodeId < kGrassSceneNodeId) {
            materialPushConstants.textureFlags |= kTerrainWaterFlag;
        }
        materialPushConstants.metallic = material.metallic;
        materialPushConstants.roughness = material.roughness;
        materialPushConstants.opacity = material.transitionOpacity && packet.transitionEnabled
            ? material.opacity * packet.transitionProgress : material.opacity;
        const WaterShaderSettings& waterSettings = material.waterShaderSettings;
        materialPushConstants.waterFlow = glm::vec4(
            waterSettings.flowDirection,
            waterSettings.flowSpeed,
            waterSettings.flowStrength
        );
        materialPushConstants.waterSurface = glm::vec4(
            waterSettings.flowTurbulence,
            waterSettings.waveScale,
            waterSettings.waveHeight,
            0.0f
        );
        if (!isWaterShaderConfiguration(material.shaderConfiguration)) {
            // The default shader uses this slot for emission. Water shaders
            // keep the same 128-byte push-constant layout for compatibility
            // with Vulkan devices that only expose the guaranteed minimum.
            materialPushConstants.waterSurface = glm::vec4(
                material.emissionColor,
                material.emissionStrength
            );
        }
        if (material.customParameters) {
            materialPushConstants.waterFlow = material.shaderParameters0;
            materialPushConstants.waterSurface = material.shaderParameters1;
        }
        const auto& fragment = material.shaderConfiguration.shader(ShaderStage::Fragment);
        if (item.cutHeat > 0) materialPushConstants.waterSurface = {0.12f, 1.8f, 3.2f, item.cutHeat};
        if (material.alphaCutoff >= 0.0f && (fragment.empty() || fragment == kDefaultFragmentShader)) {
            // The base shader reuses an unused component to stay within 128 bytes.
            materialPushConstants.textureFlags |= kAlphaTestFlag;
            materialPushConstants.waterFlow.x = material.alphaCutoff;
        }
        if (fragment == "shader_terrain.frag") {
            materialPushConstants.waterFlow = grassFadeDistances(GrassLod::CrossCard, packet.camera.paintedTerrain());
            materialPushConstants.waterSurface = glm::vec4(
                grassGroundCoverEnabled ? 1.0f : 0.0f,
                glm::vec3(packet.terrainLayers)
            );
            materialPushConstants.metallic = packet.ochreDirtRatio;
        }
        if (item.grassLod) {
            materialPushConstants.waterFlow = grassFadeDistances(*item.grassLod, packet.camera.paintedTerrain());
            materialPushConstants.metallic = packet.ochreDirtRatio;
            materialPushConstants.waterSurface.x = packet.grassHeightScale;
            materialPushConstants.waterSurface.w = static_cast<float>(*item.grassLod);
            if (*item.grassLod == GrassLod::CrossCard) {
                materialPushConstants.waterSurface.y = kGrassCardMinWidth;
                materialPushConstants.waterSurface.z = grassBillboardVisibility;
            } else if (*item.grassLod == GrassLod::NearMesh) {
                // LOD0 has no fade-in, so reuse the first component for the growth noise frequency.
                materialPushConstants.waterFlow.x = 1.0f / packet.grassGrowth.noiseSize;
                materialPushConstants.waterSurface.y = glm::radians(packet.grassGrowth.minimumTilt);
                materialPushConstants.waterSurface.z = glm::radians(packet.grassGrowth.maximumTilt);
            }
        }
        if (shadow) {
            if (isTransparentMaterial(material)) materialPushConstants.textureFlags |= kShadowBlendFlag;
            if (isWaterShaderConfiguration(shaders)) {
                materialPushConstants.textureFlags |= kShadowWaterFlag | kShadowBlendFlag;
            } else if (material.alphaCutoff >= 0.0f && !item.grassLod) {
                materialPushConstants.textureFlags |= kShadowCutoutFlag;
                materialPushConstants.waterFlow.x = material.alphaCutoff;
            }
        }
        // Adjacent terrain tiles and streamed batches often share all 128
        // bytes. A descriptor change alone does not invalidate push constants.
        if (!lastConstants || std::memcmp(&*lastConstants, &materialPushConstants, sizeof(materialPushConstants))) {
            vkCmdPushConstants(commandBuffer, pipelineLayout_, kMaterialPushConstantStageFlags,
                               0, sizeof(materialPushConstants), &materialPushConstants);
            lastConstants = materialPushConstants;
        }
        const auto drawFaces = [&](VkCullModeFlags cullMode, bool secondFace = false) {
            auto& entry = pipelines[materialIndex];
            // A single grass material can also be used for flowers or woods.
            // Keep their generic pipelines separate from the two blade LODs.
            const bool blades = !shadow && packet.camera.paintedTerrain() &&
                (item.grassLod == GrassLod::NearMesh || item.grassLod == GrassLod::CrossCard) &&
                shaders.shader(ShaderStage::Vertex) == kGrassVertexShader && fragment == "shader_grass.frag" &&
                shaders.shader(ShaderStage::Geometry).empty() &&
                shaders.shader(ShaderStage::TessellationControl).empty() &&
                shaders.shader(ShaderStage::TessellationEvaluation).empty();
            auto& color = blades ? entry.blades : entry.color;
            auto& cached = drawingShared ? entry.shared : (shadow ? entry.shadow : color[hdr][secondFace]);
            if (!cached) cached = shadow ? sunShadowPipelineForMaterial(material)
                                         : graphicsPipelineForMaterial(material, hdr, cullMode, blades);
            const VkPipeline pipeline = *cached;
            if (pipeline == VK_NULL_HANDLE) return;
            if (pipeline != boundPipeline) {
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
                boundPipeline = pipeline;
            }
            if (!item.grassLod) {
                if (item.sliced) {
                    const VkBuffer triangles = uploads.sliceBuffers[frames.currentFrame_]->handle();
                    vkCmdBindVertexBuffers(commandBuffer, 0, 1, &triangles, offsets);
                    vkCmdDraw(commandBuffer, item.indices.indexCount, 1, item.indices.firstIndex, 0);
                    vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
                    return;
                }
                if (item.instances.count && usingDetailBuffer != item.streamed) {
                    const VkBuffer source = item.streamed ? grassFrame.details->handle() : buffers[1];
                    vkCmdBindVertexBuffers(commandBuffer, 1, 1, &source, offsets);
                    usingDetailBuffer = item.streamed;
                }
                const auto range = item.indices;
                vkCmdDrawIndexed(commandBuffer, range.indexCount, std::max(1u, item.instances.count),
                                 range.firstIndex, 0, item.instances.first);
                return;
            }

            const auto slot = static_cast<std::size_t>(*item.grassLod);
            vkCmdBindIndexBuffer(commandBuffer, uploads.grassIndexBuffer_->handle(), 0, VK_INDEX_TYPE_UINT16);
            if (meadow) {
                const auto& span = grassFrame.lodSpans[slot];
                const auto tuft = *item.grassLod == GrassLod::NearMesh ? kMeadowNearTuft : kMeadowFarTuft;
                const VkBuffer buffer = grassFrame.source->handle();
                vkCmdBindVertexBuffers(commandBuffer, 0, 1, &buffer, offsets);
                vkCmdDrawIndexed(commandBuffer, tuft.indexCount, span.instanceCount, tuft.firstIndex, 0, span.firstInstance);
            } else if (!shadow && grassComputeActive && nodeTransform == glm::mat4(1.0f)) {
                if (slot < kGrassLodSlotCount && grassFrame.lodSpans[slot].instanceCount > 0) {
                    const VkBuffer compactedBuffer = grassFrame.compacted->handle();
                    const VkDeviceSize instanceOffset =
                        static_cast<VkDeviceSize>(grassFrame.lodSpans[slot].firstInstance) *
                        sizeof(GrassInstance);
                    vkCmdBindVertexBuffers(commandBuffer, 0, 1, &compactedBuffer, &instanceOffset);
                    vkCmdDrawIndexedIndirect(
                        commandBuffer,
                        grassFrame.indirect->handle(),
                        static_cast<VkDeviceSize>(slot) * sizeof(VkDrawIndexedIndirectCommand),
                        1,
                        sizeof(VkDrawIndexedIndirectCommand)
                    );
                    ++grassIndirectDrawCalls;
                }
            } else {
                const VkBuffer instanceBuffer = grassFrame.source->handle();
                vkCmdBindVertexBuffers(commandBuffer, 0, 1, &instanceBuffer, offsets);
                const auto geometry = terrainGrassTemplate(*item.grassLod, packet.camera.paintedTerrain());
                const auto clipFromGrass = shadow ? std::optional(targets.sunShadowClipFromWorld_[cascade] * nodeTransform)
                    : (clipFromScene ? std::optional(*clipFromScene * nodeTransform) : std::nullopt);
                const bool cullCrossCardInner = !shadow && *item.grassLod == GrassLod::CrossCard &&
                    nodeTransform == glm::mat4(1.0f);
                const auto worldEye = packet.worldEye;
                const float innerCullRadiusSq = materialPushConstants.waterFlow.x * materialPushConstants.waterFlow.x;
                std::uint32_t first = 0;
                std::uint32_t count = 0;
                for (const auto& range : packet.grassRanges) {
                    if (range.lod != *item.grassLod) continue;
                    if (cullCrossCardInner) {
                        const glm::vec3 farthest = glm::max(
                            glm::abs(worldEye - range.minimum),
                            glm::abs(worldEye - range.maximum)
                        );
                        if (glm::dot(farthest, farthest) <= innerCullRadiusSq) continue;
                    }
                    // Larger blades can reach past the baked instance bounds.
                    const float expansion = isGrassVegetation(*item.grassLod)
                        ? 3.0f * std::max(0.0f, packet.grassHeightScale - 1.0f) : 0.0f;
                    if (clipFromGrass && isOutsideVulkanFrustum(*clipFromGrass,
                        range.minimum - glm::vec3(expansion),
                        range.maximum + glm::vec3(expansion))) continue;
                    if (count && first + count != range.firstInstance) {
                        vkCmdDrawIndexed(commandBuffer, geometry.indexCount, count, geometry.firstIndex, 0, first);
                        count = 0;
                    }
                    if (!count) first = range.firstInstance;
                    count += range.instanceCount;
                }
                if (count) vkCmdDrawIndexed(commandBuffer, geometry.indexCount, count, geometry.firstIndex, 0, first);
            }
            vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
            vkCmdBindIndexBuffer(commandBuffer, uploads.indexBuffer_->handle(), 0, VK_INDEX_TYPE_UINT32);
        };
        if (shadow) {
            drawFaces(VK_CULL_MODE_NONE);
        } else if (material.doubleSided && material.drawBackFacesFirst && isTransparentMaterial(material)) {
            drawFaces(VK_CULL_MODE_FRONT_BIT);
            drawFaces(VK_CULL_MODE_BACK_BIT, true);
        } else {
            drawFaces(material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT);
        }
    };

    const bool drawDaylight = options.skybox && frames.currentFrame_ < skyboxDescriptorSets_.size();
    // Preserve the draw order when an opaque material deliberately skips depth writes.
    const bool skyBeforeOpaque = drawDaylight && std::any_of(opaque.begin(), opaque.end(),
        [&](const DrawItem& item) { return !packet.materials[item.materialIndex].depthWrite; });
    const auto drawSky = [&](bool hdr) {
        vkCmdBindPipeline(
            commandBuffer,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            hdr ? hdrSkyboxPipeline_ : skyboxPipeline_
        );
        const VkDescriptorSet& skyboxDescriptorSet = skyboxDescriptorSets_[frames.currentFrame_];
        vkCmdBindDescriptorSets(
            commandBuffer,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            pipelineLayout_,
            0,
            1,
            &skyboxDescriptorSet,
            1,
            &uniformOffset
        );
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        boundPipeline = VK_NULL_HANDLE;
        boundSet = VK_NULL_HANDLE;
    };

    std::size_t sharedCount = 0;
    const auto drawOpaque = [&](bool hdr, bool snapshotOnly = false) {
        if (skyBeforeOpaque) drawSky(hdr);
        boundPipeline = VK_NULL_HANDLE;
        boundSet = VK_NULL_HANDLE;
        lastConstants.reset();
        for (const auto& item : opaque.subspan(sharedCount)) {
            if (!snapshotOnly || !item.grassLod) drawPart(item, hdr);
        }
        // Fill the remaining clear-depth pixels before capturing the scene for water.
        if (drawDaylight && !skyBeforeOpaque) drawSky(hdr);
    };

    const auto drawParticles = [&](bool hdr, bool shadow = false) {
        if (!packet.particles.empty()) {
            const VkBuffer particleBuffer = uploads.particleVertexBuffers_[frames.currentFrame_]->handle();
            const VkDeviceSize particleOffset = 0;
            vkCmdBindVertexBuffers(commandBuffer, 0, 1, &particleBuffer, &particleOffset);
            for (const ParticleDrawRange& range : packet.particles) {
                VkDescriptorSet particleDescriptorSet;
                if (range.nodeId) {
                    const auto descriptorIt = particleDescriptorSets_.find(*range.nodeId);
                    if (descriptorIt == particleDescriptorSets_.end()) continue;
                    particleDescriptorSet = descriptorIt->second[frames.currentFrame_];
                } else {
                    if (shadow) continue;
                    particleDescriptorSet = descriptorSets_[frames.currentFrame_ * materialCount];
                }
                const VkPipeline particlePipeline = shadow ? targets.sunShadowParticlePipeline_
                    : (range.blendMode == ParticleSystemSettings::BlendMode::Additive
                        ? (hdr ? hdrParticleAdditivePipeline_ : particleAdditivePipeline_)
                        : (hdr ? hdrParticleAlphaPipeline_ : particleAlphaPipeline_));
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, particlePipeline);
                vkCmdBindDescriptorSets(
                    commandBuffer,
                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                    pipelineLayout_,
                    0,
                    1,
                    &particleDescriptorSet,
                    1,
                    &uniformOffset
                );
                MaterialPushConstants particlePushConstants{};
                particlePushConstants.textureFlags = range.nodeId && uploads.particleTextures_.contains(*range.nodeId) ? 1u : 0u;
                vkCmdPushConstants(
                    commandBuffer,
                    pipelineLayout_,
                    kMaterialPushConstantStageFlags,
                    0,
                    sizeof(MaterialPushConstants),
                    &particlePushConstants
                );
                vkCmdDraw(commandBuffer, range.vertexCount, 1, range.firstVertex, 0);
            }
        }
    };

    recordGrassCull(commandBuffer, packet, grassComputeActive);
    recordShadowAtlas(commandBuffer, [&](std::uint32_t i) {
        // Swap the camera UBO slice while keeping the material descriptors and live geometry.
        uniformOffset = uploads.uniformSliceStride_ * (i + 1);
        boundPipeline = VK_NULL_HANDLE;
        boundSet = VK_NULL_HANDLE;
        vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
        lastConstants.reset();
        for (const auto& item : casters) {
            if (item.terrainSections.empty()) {
                drawPart(item, false, static_cast<int>(i));
                continue;
            }
            const auto clip = targets.sunShadowClipFromWorld_[i] * item.transform;
            const auto outside = [&](const TerrainChunkBounds& box) {
                return targets.shadowReceivers[i].outside(item.transform, box.minimum, box.maximum) ||
                       isOutsideVulkanFrustum(clip, box.minimum, box.maximum);
            };
            if (outside(*item.bounds)) continue;
            auto part = item;
            part.bounds.reset();
            visibleTerrainRanges(item.terrainSections, outside, [&](MeshIndexRange range) {
                part.indices = range;
                drawPart(part, false, static_cast<int>(i));
            });
        }
        drawParticles(false, true);
    });
    uniformOffset = 0;
    if (plan.preview) recordResourcePreview(commandBuffer, *packet.preview);
    vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
    vkCmdBindIndexBuffer(commandBuffer, uploads.indexBuffer_->handle(), 0, VK_INDEX_TYPE_UINT32);

    const SceneRenderTarget& sceneTarget = targets.sceneRenderTargets_[frames.currentFrame_];
    const bool hdr = plan.path == FramePath::Hdr;
    const auto& hdrSettings = options.hdr;
    const auto postProcessEffect = plan.postEffect;
    const bool directSdr = plan.path == FramePath::DirectSdr;
    const bool isTornadoPreview = packet.tornadoBackground;
    const glm::vec3 background = hdr ? hdrSettings.clearColor
        : (isTornadoPreview ? glm::vec3(0.0015f, 0.0025f, 0.0100f)
                            : glm::vec3(0.015f, 0.02f, 0.03f));

    // Share only the identical leading draws. Never move a draw across
    // grass, the sky, an unsupported shader or a depth-write exception.
    if (hdr && needsOpaqueSnapshot && !skyBeforeOpaque && sharedSnapshotEnabled_ &&
        targets.hdrComposition_->sharedPass()) {
        for (const auto& item : opaque) {
            if (item.grassLod) break;
            auto& entry = pipelines[item.materialIndex].shared;
            if (!entry) entry = sharedSnapshotPipeline(packet.materials[item.materialIndex], packet.camera.paintedTerrain());
            if (!*entry) break;
            ++sharedCount;
        }
        if (sharedCount) {
            targets.hdrComposition_->beginShared(commandBuffer, frames.currentFrame_, background);
            bindSceneViewport();
            boundPipeline = VK_NULL_HANDLE;
            boundSet = VK_NULL_HANDLE;
            lastConstants.reset();
            drawingShared = true;
            for (const auto& item : opaque.first(sharedCount)) drawPart(item, true);
            drawingShared = false;
            vkCmdEndRenderPass(commandBuffer);
            targets.hdrComposition_->splitDepth(commandBuffer, frames.currentFrame_, sceneTarget);
        }
    }
    if (plan.offscreenOpaque) {
        VkRenderPassBeginInfo sceneRenderPassInfo{};
        sceneRenderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        sceneRenderPassInfo.renderPass = sharedCount ? targets.sceneLoadPass_ : targets.sceneRenderPass_;
        sceneRenderPassInfo.framebuffer = sceneTarget.framebuffer;
        sceneRenderPassInfo.renderArea.offset = {0, 0};
        sceneRenderPassInfo.renderArea.extent = extent;
        std::array<VkClearValue, 2> sceneClearValues{};
        sceneClearValues[0].color = {{background.r, background.g, background.b, 1.0f}};
        sceneClearValues[1].depthStencil = {1.0f, 0};
        sceneRenderPassInfo.clearValueCount = static_cast<uint32_t>(sceneClearValues.size());
        sceneRenderPassInfo.pClearValues = sceneClearValues.data();
        vkCmdBeginRenderPass(commandBuffer, &sceneRenderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
        bindSceneViewport();

        drawOpaque(false, hdr && needsOpaqueSnapshot);
        vkCmdEndRenderPass(commandBuffer);
    }

    if (hdr) {
        if (needsOpaqueSnapshot) {
            // Expose the opaque snapshot only to materials that request it.
            VkImageMemoryBarrier depth{};
            depth.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            depth.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            depth.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            depth.oldLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            depth.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            depth.srcQueueFamilyIndex = depth.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            depth.image = sceneTarget.depthImage;
            depth.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
            VkImageMemoryBarrier color = depth;
            color.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            color.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            color.image = sceneTarget.colorImage;
            color.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            const std::array barriers{color, depth};
            vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, uint32_t(barriers.size()), barriers.data());
        }
        targets.hdrComposition_->beginGeometry(commandBuffer, frames.currentFrame_, hdrSettings.clearColor, sharedCount != 0);
        bindSceneViewport();
        drawOpaque(true);
        for (const DrawItem& item : transparent) drawPart(item, true);
        drawPlayerAfterimages(true);
        drawParticles(true);
        drawRealtimeEffects(commandBuffer, true);
        vkCmdEndRenderPass(commandBuffer);
        const auto postSource = drawRealtimePost(commandBuffer, 0, false);
        targets.hdrComposition_->beginPresentation(commandBuffer, frames.currentFrame_,
            frames.swapChain_->framebuffers()[imageIndex], hdrSettings, postSource,
            options.afterBloom ? HdrComposition::PostDraw([&](unsigned source) {
                return drawRealtimePost(commandBuffer, source, true);
            }) : HdrComposition::PostDraw{});
    } else {
        if (!directSdr) recordLegacySceneTransfer(commandBuffer, imageIndex);
        VkRenderPassBeginInfo renderPassInfo{};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        renderPassInfo.renderPass = directSdr ? targets.directSdrRenderPass_ : targets.renderPass_;
        renderPassInfo.framebuffer = frames.swapChain_->framebuffers()[imageIndex];
        renderPassInfo.renderArea.offset = {0, 0};
        renderPassInfo.renderArea.extent = extent;
        std::array<VkClearValue, 2> clearValues{};
        clearValues[0].color = {{background.r, background.g, background.b, 1.0f}};
        clearValues[1].depthStencil = {1.0f, 0};
        if (directSdr) {
            renderPassInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
            renderPassInfo.pClearValues = clearValues.data();
        }
        vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
        bindSceneViewport();

        if (directSdr) {
            drawOpaque(false);
        } else {
            // The demo is a regular full-screen pass over the off-screen scene. It
            // uses the same descriptor set and push-constant ABI as material shaders,
            // so no special render target or model-dependent path is introduced.
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, postProcessPipeline_);
            const VkDescriptorSet& postProcessDescriptorSet =
                descriptorSets_[static_cast<std::size_t>(frames.currentFrame_) * materialCount];
            vkCmdBindDescriptorSets(
                commandBuffer,
                VK_PIPELINE_BIND_POINT_GRAPHICS,
                pipelineLayout_,
                0,
                1,
                &postProcessDescriptorSet,
                1,
                &uniformOffset
            );
            MaterialPushConstants postProcessConstants{};
            postProcessConstants.textureFlags = postProcessEffect;
            postProcessConstants.metallic = options.strength;
            postProcessConstants.roughness = options.parameter;
            postProcessConstants.opacity = options.split ? 1.0f : 0.0f;
            postProcessConstants.waterFlow = glm::vec4(options.splitPosition, 0.0f, 0.0f, 0.0f);
            vkCmdPushConstants(
                commandBuffer,
                pipelineLayout_,
                kMaterialPushConstantStageFlags,
                0,
                sizeof(MaterialPushConstants),
                &postProcessConstants
            );
            vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        }

        boundPipeline = VK_NULL_HANDLE;
        boundSet = VK_NULL_HANDLE;
        lastConstants.reset();
        for (const DrawItem& item : transparent) drawPart(item, false);
        drawPlayerAfterimages(false);
        drawParticles(false);
        drawRealtimeEffects(commandBuffer, false);
    }

    if (!hdr && !packet.boundingBox.empty()) {
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, boundingBoxPipeline_);

        const VkBuffer boundingBoxBuffer = uploads.boundingBoxVertexBuffers_[frames.currentFrame_]->handle();
        const VkDeviceSize boundingBoxOffset = 0;
        vkCmdBindVertexBuffers(commandBuffer, 0, 1, &boundingBoxBuffer, &boundingBoxOffset);

        const VkDescriptorSet& uniformDescriptorSet = descriptorSets_[frames.currentFrame_ * materialCount];
        vkCmdBindDescriptorSets(
            commandBuffer,
            VK_PIPELINE_BIND_POINT_GRAPHICS,
            pipelineLayout_,
            0,
            1,
            &uniformDescriptorSet,
            1,
            &uniformOffset
        );
        MaterialPushConstants boundingBoxPushConstants{};
        vkCmdPushConstants(
            commandBuffer,
            pipelineLayout_,
            kMaterialPushConstantStageFlags,
            0,
            sizeof(MaterialPushConstants),
            &boundingBoxPushConstants
        );
        vkCmdDraw(commandBuffer, static_cast<uint32_t>(packet.boundingBox.size()), 1, 0, 0);
    }

    hooks.overlay(commandBuffer);

    vkCmdEndRenderPass(commandBuffer);
    grassFrame.lastFrameComputeActive = grassComputeActive;
    grassFrame.lastFrameActiveLods = activeGrassLods;
    grassFrame.lastFrameIndirectDrawCalls = grassIndirectDrawCalls;
    if (captureScreenshot && !options.output.empty() && grassComputeActive &&
        uploads.grassIndirectReadbackBuffer_ != nullptr) {
        constexpr VkDeviceSize indirectBytes =
            sizeof(VkDrawIndexedIndirectCommand) * kGrassLodSlotCount;
        VkBufferMemoryBarrier indirectToTransfer{};
        indirectToTransfer.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        indirectToTransfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        indirectToTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        indirectToTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        indirectToTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        indirectToTransfer.buffer = grassFrame.indirect->handle();
        indirectToTransfer.offset = 0;
        indirectToTransfer.size = indirectBytes;
        vkCmdPipelineBarrier(
            commandBuffer,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 0, nullptr, 1, &indirectToTransfer, 0, nullptr
        );
        VkBufferCopy readbackCopy{};
        readbackCopy.size = indirectBytes;
        vkCmdCopyBuffer(
            commandBuffer,
            grassFrame.indirect->handle(),
            uploads.grassIndirectReadbackBuffer_->handle(),
            1,
            &readbackCopy
        );
    }
    if (captureScreenshot) {
        recordScreenshotCopy(commandBuffer, imageIndex);
    }
    if (frames.timestamps) {
        vkCmdWriteTimestamp(commandBuffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, frames.timestamps, query + 1);
        frames.recorded[frames.currentFrame_] = true;
    }
    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        throw std::runtime_error("failed to record command buffer!");
    }
}

} // namespace VulkCore
