#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>

namespace VulkCore {
using namespace renderer_detail;

void VulkanRenderer::clearMaterialResources() {
    frames.context_->waitIdle();
    uploads.materialTextures_.clear();
    uploads.normalTextures_.clear();
    uploads.specularTextures_.clear();
    uploads.alphaMaskTextures_.clear();
    uploads.fallbackTexture_.reset();
    uploads.fallbackNormalTexture_.reset();
    descriptorSets_.clear();
    skyboxDescriptorSets_.clear();
    particleDescriptorSets_.clear();
    if (descriptorPool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(frames.context_->device(), descriptorPool_, nullptr);
        descriptorPool_ = VK_NULL_HANDLE;
    }
}

void VulkanRenderer::createUniformBuffers() {
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(frames.context_->physicalDevice(), &properties);
    const VkDeviceSize alignment = properties.limits.minUniformBufferOffsetAlignment;
    uploads.uniformSliceStride_ = static_cast<std::uint32_t>(((sizeof(UniformBufferObject) + alignment - 1) / alignment) * alignment);
    const VkDeviceSize bufferSize = uploads.uniformSliceStride_ * (targets.sunShadowRenderPass_ ? 1 + kSunShadowCascadeCount : 1);
    uploads.uniformBuffers_.resize(kMaxFramesInFlight);

    for (auto& uniformBuffer : uploads.uniformBuffers_) {
        uniformBuffer = std::make_unique<Buffer>(
            *frames.context_,
            bufferSize,
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
        );
    }
}

void VulkanRenderer::createDescriptorPool(std::size_t count, std::uint32_t maxSystems) {
    materialSlots = count;
    particleCapacity = maxSystems;
    const uint32_t materialCount = static_cast<uint32_t>(materialSlots);
    const uint32_t materialDescriptorCount = kMaxFramesInFlight * materialCount;
    const uint32_t particleDescriptorCapacity =
        kMaxFramesInFlight * particleCapacity;
    const uint32_t skyboxDescriptorCount = kMaxFramesInFlight;
    std::array<VkDescriptorPoolSize, 3> poolSizes{};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    poolSizes[0].descriptorCount =
        materialDescriptorCount + particleDescriptorCapacity + skyboxDescriptorCount;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSizes[1].descriptorCount = (materialDescriptorCount + particleDescriptorCapacity + skyboxDescriptorCount) *
        kMaterialImageBindingCount;
    poolSizes[2] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
        materialDescriptorCount + particleDescriptorCapacity + skyboxDescriptorCount};

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
    poolInfo.pPoolSizes = poolSizes.data();
    poolInfo.maxSets =
        materialDescriptorCount + particleDescriptorCapacity + skyboxDescriptorCount;

    if (vkCreateDescriptorPool(frames.context_->device(), &poolInfo, nullptr, &descriptorPool_) != VK_SUCCESS) {
        throw std::runtime_error("failed to create descriptor pool!");
    }
}

void VulkanRenderer::createDescriptorSets(std::span<const MaterialData> materials) {
    if (materials.size() != materialSlots) throw std::logic_error("Material count changed during binding");
    const uint32_t materialCount = static_cast<uint32_t>(materialSlots);
    const uint32_t descriptorSetCount = kMaxFramesInFlight * materialCount;
    if (!uploads.fallbackTexture_) {
        const std::vector<std::uint8_t> whitePixel = {255, 255, 255, 255};
        uploads.fallbackTexture_ = std::make_unique<Texture>(*frames.context_, whitePixel, 1, 1);
    }
    if (!uploads.fallbackNormalTexture_) {
        const std::vector<std::uint8_t> flatNormalPixel = {128, 128, 255, 255};
        uploads.fallbackNormalTexture_ = std::make_unique<Texture>(
            *frames.context_,
            flatNormalPixel,
            1,
            1,
            false,
            TextureColorSpace::Linear
        );
    }

    if (!uploads.fallbackTerrainLayers_) {
        const std::vector<std::uint8_t> whitePixel = {255, 255, 255, 255};
        uploads.fallbackTerrainLayers_ = std::make_unique<Texture>(*frames.context_, whitePixel, 1, 1, true);
    }

    uploads.materialTextures_.resize(materialCount);
    uploads.normalTextures_.resize(materialCount);
    uploads.specularTextures_.resize(materialCount);
    uploads.alphaMaskTextures_.resize(materialCount);
    const Texture& cloudFields = uploads.skyCloudFields_ ? *uploads.skyCloudFields_ : *uploads.fallbackTexture_;
    const VkDescriptorImageInfo cloudInfo{
        cloudFields.sampler(), cloudFields.imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    };
    std::vector<VkDescriptorSetLayout> layouts(descriptorSetCount, descriptorSetLayout_);

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool_;
    allocInfo.descriptorSetCount = descriptorSetCount;
    allocInfo.pSetLayouts = layouts.data();

    descriptorSets_.resize(descriptorSetCount);
    if (vkAllocateDescriptorSets(frames.context_->device(), &allocInfo, descriptorSets_.data()) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate descriptor sets!");
    }

    for (uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
        auto& roadFrame = uploads.roadFrameBuffers_[i];
        if (!roadFrame.buffer) {
            const std::array<std::uint32_t, 5> emptyIndex{};
            roadFrame.buffer = std::make_unique<Buffer>(*frames.context_, sizeof(emptyIndex),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            roadFrame.buffer->upload(emptyIndex.data(), sizeof(emptyIndex));
        }
        bindRoadIndex(i, materialSlots);
        for (uint32_t materialIndex = 0; materialIndex < materialCount; ++materialIndex) {
            const std::size_t descriptorSetIndex =
                static_cast<std::size_t>(i) * materialCount + materialIndex;
            const Texture* texture = uploads.materialTextures_[materialIndex].get();
            if (texture == nullptr) {
                texture = uploads.fallbackTexture_.get();
            }
            const Texture* normalTexture = uploads.normalTextures_[materialIndex].get();
            if (normalTexture == nullptr) {
                normalTexture = uploads.fallbackNormalTexture_.get();
            }
            const Texture* specularTexture = uploads.specularTextures_[materialIndex].get();
            if (specularTexture == nullptr) {
                specularTexture = uploads.fallbackTexture_.get();
            }
            if (texture == nullptr || normalTexture == nullptr || specularTexture == nullptr) {
                throw std::runtime_error("material has no usable texture fallback");
            }

            VkDescriptorBufferInfo bufferInfo{};
            bufferInfo.buffer = uploads.uniformBuffers_[i]->handle();
            bufferInfo.offset = 0;
            bufferInfo.range = sizeof(UniformBufferObject);

            const auto& fragment = materials[materialIndex].shaderConfiguration.shader(ShaderStage::Fragment);
            const bool terrainMaterial = fragment == "shader_terrain.frag";
            const bool grassMaterial = fragment == "shader_grass.frag";
            const Texture* mask = uploads.alphaMaskTextures_[materialIndex].get();
            // Terrain owns bindings 1/3 for the baked maps. Use its otherwise idle
            // specular/mask slots (4/8) for linear brushwork and rock relief.
            if (terrainMaterial) {
                specularTexture = texture;
                mask = normalTexture;
                texture = uploads.terrainMacroAlbedo_ ? uploads.terrainMacroAlbedo_.get() : uploads.fallbackTexture_.get();
                normalTexture = uploads.terrainRockCoverage_ ? uploads.terrainRockCoverage_.get() : uploads.fallbackTexture_.get();
            }
            if (grassMaterial && uploads.terrainGrass_.specular) specularTexture = uploads.terrainGrass_.specular.get();

            if (mask == nullptr) mask = uploads.fallbackTexture_.get();
            const VkDescriptorImageInfo maskInfo{
                mask->sampler(), mask->imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            };
            VkDescriptorImageInfo imageInfos[3]{};
            for (VkDescriptorImageInfo& imageInfo : imageInfos) {
                imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            }
            imageInfos[0].imageView = texture->imageView();
            imageInfos[0].sampler = texture->sampler();
            imageInfos[1].imageView = normalTexture->imageView();
            imageInfos[1].sampler = normalTexture->sampler();
            imageInfos[2].imageView = specularTexture->imageView();
            imageInfos[2].sampler = specularTexture->sampler();

            const auto layerInfo = [this](const std::unique_ptr<Texture>& layers) {
                const Texture& image = layers ? *layers : *uploads.fallbackTerrainLayers_;
                return VkDescriptorImageInfo{
                    image.sampler(), image.imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                };
            };
            // Water uses the same two array slots as terrain, with its own material data.
            const bool waterMaterial = fragment == "shader_water.frag";
            const std::array terrainImageInfos = {
                layerInfo(waterMaterial ? uploads.terrainWaterPalette_ :
                    (grassMaterial ? uploads.terrainGrass_.crossAlbedo : uploads.terrainAlbedoLayers_)),
                layerInfo(waterMaterial ? uploads.terrainWaterWaves_ :
                    (terrainMaterial ? uploads.terrainMaterialMaps_ :
                     (grassMaterial ? uploads.terrainGrass_.details : uploads.fallbackTerrainLayers_)))
            };

            VkDescriptorImageInfo depthImageInfo{};
            depthImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            depthImageInfo.imageView = targets.sceneRenderTargets_[i].depthImageView;
            depthImageInfo.sampler = targets.sceneRenderTargets_[i].depthSampler;

            // The ground, grass and flowers share a linear soil/tone/height map.
            const bool meadowCover = fragment == "shader_grass_meadow.frag" ||
                fragment == "shader_meadow_ground.frag" || fragment.starts_with("field_");
            const Texture* grassAlbedo = (grassMaterial || meadowCover) ? uploads.terrainGrass_.bladeAlbedo.get() : nullptr;
            if (terrainMaterial) grassAlbedo = uploads.terrainGrass_.groundCover.get();
            if (!grassAlbedo) grassAlbedo = terrainMaterial ? uploads.fallbackTexture_.get() : texture;
            const VkDescriptorImageInfo grassAlbedoInfo{
                grassAlbedo->sampler(), grassAlbedo->imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
            };
            const auto shadowInfo = sunShadowImageInfo(i);
            std::array<VkWriteDescriptorSet, kMaterialImageBindingCount> descriptorWrites{};
            descriptorWrites[10] = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorSets_[descriptorSetIndex],
                kSkyCloudFieldsBinding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &cloudInfo, nullptr, nullptr
            };
            descriptorWrites[9] = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorSets_[descriptorSetIndex],
                kSunShadowBinding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shadowInfo, nullptr, nullptr
            };
            descriptorWrites[7] = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorSets_[descriptorSetIndex],
                kAlphaMaskBinding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &maskInfo, nullptr, nullptr
            };
            descriptorWrites[8] = {
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorSets_[descriptorSetIndex],
                kTerrainGrassAlbedoBinding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &grassAlbedoInfo, nullptr, nullptr
            };
            descriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[0].dstSet = descriptorSets_[descriptorSetIndex];
            descriptorWrites[0].dstBinding = 0;
            descriptorWrites[0].dstArrayElement = 0;
            descriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            descriptorWrites[0].descriptorCount = 1;
            descriptorWrites[0].pBufferInfo = &bufferInfo;

            descriptorWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[1].dstSet = descriptorSets_[descriptorSetIndex];
            descriptorWrites[1].dstBinding = 1;
            descriptorWrites[1].dstArrayElement = 0;
            descriptorWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            descriptorWrites[1].descriptorCount = 1;
            descriptorWrites[1].pImageInfo = &imageInfos[0];

            descriptorWrites[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[2].dstSet = descriptorSets_[descriptorSetIndex];
            descriptorWrites[2].dstBinding = 3;
            descriptorWrites[2].dstArrayElement = 0;
            descriptorWrites[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            descriptorWrites[2].descriptorCount = 1;
            descriptorWrites[2].pImageInfo = &imageInfos[1];

            descriptorWrites[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[3].dstSet = descriptorSets_[descriptorSetIndex];
            descriptorWrites[3].dstBinding = 4;
            descriptorWrites[3].dstArrayElement = 0;
            descriptorWrites[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            descriptorWrites[3].descriptorCount = 1;
            descriptorWrites[3].pImageInfo = &imageInfos[2];

            descriptorWrites[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            descriptorWrites[4].dstSet = descriptorSets_[descriptorSetIndex];
            descriptorWrites[4].dstBinding = 5;
            descriptorWrites[4].dstArrayElement = 0;
            descriptorWrites[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            descriptorWrites[4].descriptorCount = 1;
            descriptorWrites[4].pImageInfo = &depthImageInfo;

            for (std::size_t layerIndex = 0; layerIndex < terrainImageInfos.size(); ++layerIndex) {
                auto& write = descriptorWrites[5 + layerIndex];
                write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                write.dstSet = descriptorSets_[descriptorSetIndex];
                write.dstBinding = static_cast<uint32_t>(6 + layerIndex);
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.descriptorCount = 1;
                write.pImageInfo = &terrainImageInfos[layerIndex];
            }

            vkUpdateDescriptorSets(
                frames.context_->device(),
                static_cast<uint32_t>(descriptorWrites.size()),
                descriptorWrites.data(),
                0,
                nullptr
            );
        }
    }
    skyboxDescriptorSets_.clear();
    std::array<VkDescriptorSetLayout, kMaxFramesInFlight> skyboxLayouts{};
    skyboxLayouts.fill(descriptorSetLayout_);
    skyboxDescriptorSets_.resize(kMaxFramesInFlight);
    VkDescriptorSetAllocateInfo skyboxAllocateInfo{};
    skyboxAllocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    skyboxAllocateInfo.descriptorPool = descriptorPool_;
    skyboxAllocateInfo.descriptorSetCount = kMaxFramesInFlight;
    skyboxAllocateInfo.pSetLayouts = skyboxLayouts.data();
    if (vkAllocateDescriptorSets(
            frames.context_->device(),
            &skyboxAllocateInfo,
            skyboxDescriptorSets_.data()
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate skybox descriptor sets");
    }

    const Texture* skyboxDescriptorTexture = uploads.skyboxTexture_ != nullptr
        ? uploads.skyboxTexture_.get()
        : uploads.fallbackTexture_.get();
    if (skyboxDescriptorTexture == nullptr) {
        throw std::runtime_error("skybox has no usable texture fallback");
    }
    for (std::uint32_t frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex) {
        VkDescriptorBufferInfo bufferInfo{};
        bufferInfo.buffer = uploads.uniformBuffers_[frameIndex]->handle();
        bufferInfo.range = sizeof(UniformBufferObject);

        VkDescriptorImageInfo imageInfo{};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = skyboxDescriptorTexture->imageView();
        imageInfo.sampler = skyboxDescriptorTexture->sampler();

        std::array<VkWriteDescriptorSet, 3> writes{};
        writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, skyboxDescriptorSets_[frameIndex],
            kSkyCloudFieldsBinding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &cloudInfo, nullptr, nullptr};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = skyboxDescriptorSets_[frameIndex];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo = &bufferInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = skyboxDescriptorSets_[frameIndex];
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].descriptorCount = 1;
        writes[1].pImageInfo = &imageInfo;

        vkUpdateDescriptorSets(
            frames.context_->device(),
            static_cast<std::uint32_t>(writes.size()),
            writes.data(),
            0,
            nullptr
        );
    }

    updateSceneTextureDescriptors();
    particleDescriptorSets_.clear();
}

void VulkanRenderer::releaseParticle(std::uint32_t nodeId) {
    if (const auto it = particleDescriptorSets_.find(nodeId); it != particleDescriptorSets_.end()) {
        if (descriptorPool_) {
            vkFreeDescriptorSets(frames.context_->device(), descriptorPool_, kMaxFramesInFlight, it->second.data());
        }
        particleDescriptorSets_.erase(it);
    }
    uploads.particleTextures_.erase(nodeId);
}

void VulkanRenderer::createParticleDescriptorSets(std::uint32_t nodeId) {
    if (particleDescriptorSets_.contains(nodeId)) {
        updateParticleTextureDescriptors(nodeId);
        return;
    }
    if (particleDescriptorSets_.size() >= particleCapacity) {
        std::cerr << "warning: particle descriptor capacity reached; node "
                  << nodeId << " will not be rendered\n";
        return;
    }

    std::array<VkDescriptorSetLayout, kMaxFramesInFlight> layouts{};
    layouts.fill(descriptorSetLayout_);
    std::array<VkDescriptorSet, kMaxFramesInFlight> descriptorSets{};
    VkDescriptorSetAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocateInfo.descriptorPool = descriptorPool_;
    allocateInfo.descriptorSetCount = kMaxFramesInFlight;
    allocateInfo.pSetLayouts = layouts.data();
    if (vkAllocateDescriptorSets(
            frames.context_->device(),
            &allocateInfo,
            descriptorSets.data()
        ) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate particle descriptor sets");
    }
    particleDescriptorSets_.emplace(nodeId, descriptorSets);
    updateParticleTextureDescriptors(nodeId);
}

void VulkanRenderer::updateParticleTextureDescriptors(std::uint32_t nodeId) {
    const auto descriptorIt = particleDescriptorSets_.find(nodeId);
    if (descriptorIt == particleDescriptorSets_.end()) {
        return;
    }

    const Texture* texture = uploads.fallbackTexture_.get();
    const auto textureIt = uploads.particleTextures_.find(nodeId);
    if (textureIt != uploads.particleTextures_.end() && textureIt->second != nullptr) {
        texture = textureIt->second.get();
    }
    if (texture == nullptr) {
        throw std::runtime_error("particle system has no usable texture fallback");
    }

    for (std::uint32_t frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex) {
        VkDescriptorBufferInfo bufferInfo{};
        bufferInfo.buffer = uploads.uniformBuffers_[frameIndex]->handle();
        bufferInfo.offset = 0;
        bufferInfo.range = sizeof(UniformBufferObject);

        VkDescriptorImageInfo imageInfo{};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = texture->imageView();
        imageInfo.sampler = texture->sampler();

        const auto shadowInfo = sunShadowImageInfo(frameIndex);
        std::array<VkWriteDescriptorSet, 3> writes{};
        writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, descriptorIt->second[frameIndex],
            kSunShadowBinding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &shadowInfo, nullptr, nullptr};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = descriptorIt->second[frameIndex];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo = &bufferInfo;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = descriptorIt->second[frameIndex];
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[1].descriptorCount = 1;
        writes[1].pImageInfo = &imageInfo;

        vkUpdateDescriptorSets(
            frames.context_->device(),
            static_cast<std::uint32_t>(writes.size()),
            writes.data(),
            0,
            nullptr
        );
    }
}

void VulkanRenderer::updateSceneTextureDescriptors() {
    if (targets.sceneRenderTargets_.size() < kMaxFramesInFlight) {
        throw std::runtime_error("scene render targets are not initialized");
    }

    const uint32_t materialCount = static_cast<uint32_t>(materialSlots);
    for (uint32_t frameIndex = 0; frameIndex < kMaxFramesInFlight; ++frameIndex) {
        const SceneRenderTarget& target = targets.sceneRenderTargets_[frameIndex];
        for (uint32_t materialIndex = 0; materialIndex < materialCount; ++materialIndex) {
            const std::size_t descriptorSetIndex =
                static_cast<std::size_t>(frameIndex) * materialCount + materialIndex;
            VkDescriptorImageInfo sceneImageInfo{};
            sceneImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            sceneImageInfo.imageView = target.colorImageView;
            sceneImageInfo.sampler = target.colorSampler;

            VkWriteDescriptorSet sceneWrite{};
            sceneWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            sceneWrite.dstSet = descriptorSets_[descriptorSetIndex];
            sceneWrite.dstBinding = 2;
            sceneWrite.descriptorCount = 1;
            sceneWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            sceneWrite.pImageInfo = &sceneImageInfo;
            vkUpdateDescriptorSets(frames.context_->device(), 1, &sceneWrite, 0, nullptr);

            VkDescriptorImageInfo depthImageInfo{};
            depthImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            depthImageInfo.imageView = target.depthImageView;
            depthImageInfo.sampler = target.depthSampler;
            VkWriteDescriptorSet depthWrite{};
            depthWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            depthWrite.dstSet = descriptorSets_[descriptorSetIndex];
            depthWrite.dstBinding = 5;
            depthWrite.descriptorCount = 1;
            depthWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            depthWrite.pImageInfo = &depthImageInfo;
            vkUpdateDescriptorSets(frames.context_->device(), 1, &depthWrite, 0, nullptr);
        }
    }
}

void VulkanRenderer::bindRoadIndex(std::uint32_t frame, std::size_t materialCount) {
    const auto& buffer = *uploads.roadFrameBuffers_[frame].buffer;
    const VkDescriptorBufferInfo info{buffer.handle(), 0, buffer.size()};
    for (std::size_t i = 0; i < materialCount; ++i) {
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
            descriptorSets_[frame * materialCount + i], kTerrainRoadBinding, 0, 1,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info, nullptr};
        vkUpdateDescriptorSets(frames.context_->device(), 1, &write, 0, nullptr);
    }
}

} // namespace VulkCore
