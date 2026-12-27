#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"
#include "ShaderInterface.hpp"
#include "../HdrComposition.hpp"
#include "vulkcore/Render/RenderExtract.hpp"
#include <iostream>
#include <stdexcept>

namespace VulkCore {
using namespace renderer_detail;

constexpr auto kHostMemory = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr std::array<std::uint32_t, 4> kPreviewTextureBindings{1, 3, 4, kAlphaMaskBinding};

void VulkanRenderer::uploadPreview(PreviewResources& preview, const MeshData& mesh) {
    const auto device = frames.context_->device();
    const auto vertexBytes = sizeof(Vertex) * mesh.vertices.size();
    const auto indexBytes = sizeof(std::uint32_t) * mesh.indices.size();
    preview.indices = std::make_unique<Buffer>(*frames.context_, indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, kHostMemory);
    preview.indices->upload(mesh.indices.data(), indexBytes);
    for (std::size_t i = 0; i < kMaxFramesInFlight; ++i) {
        preview.vertices[i] = std::make_unique<Buffer>(*frames.context_, vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, kHostMemory);
        preview.vertices[i]->upload(mesh.vertices.data(), vertexBytes);
        preview.uniforms[i] = std::make_unique<Buffer>(*frames.context_, sizeof(UniformBufferObject),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, kHostMemory);
    }

    const auto materialCount = static_cast<std::uint32_t>(mesh.materials.size());
    const auto setCount = materialCount * kMaxFramesInFlight;
    // Scene material resources may be rebuilt while the preview stays open.
    const std::array<VkDescriptorPoolSize, 3> sizes{{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, setCount},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaterialImageBindingCount * setCount},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, setCount},
    }};
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = setCount;
    pool.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
    pool.pPoolSizes = sizes.data();
    if (vkCreateDescriptorPool(device, &pool, nullptr, &preview.descriptorPool) != VK_SUCCESS) {
        throw std::runtime_error("Could not create the preview descriptor pool.");
    }
    const std::vector<VkDescriptorSetLayout> layouts(setCount, descriptorSetLayout_);
    preview.descriptorSets.resize(setCount);
    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = preview.descriptorPool;
    allocate.descriptorSetCount = setCount;
    allocate.pSetLayouts = layouts.data();
    if (vkAllocateDescriptorSets(device, &allocate, preview.descriptorSets.data()) != VK_SUCCESS) {
        throw std::runtime_error("Could not allocate preview descriptors.");
    }

    const std::vector<std::uint8_t> white{255, 255, 255, 255};
    preview.fallback = std::make_unique<Texture>(*frames.context_, white, 1, 1);
    preview.textures.resize(materialCount);
    for (std::uint32_t i = 0; i < materialCount; ++i) {
        const auto& material = mesh.materials[i];
        const std::array source{&material.embeddedTexture, &material.embeddedNormalTexture,
            &material.embeddedSpecularTexture, &material.embeddedAlphaMask};
        std::array<VkDescriptorImageInfo, kPreviewTextureBindings.size()> images{};
        for (std::size_t j = 0; j < source.size(); ++j) {
            const auto& embedded = *source[j];
            if (!embedded.empty()) {
                preview.textures[i][j] = std::make_unique<Texture>(*frames.context_, embedded.data,
                    embedded.width, embedded.height, false,
                    embedded.srgb ? TextureColorSpace::Srgb : TextureColorSpace::Linear);
            }
            const auto& texture = preview.textures[i][j] ? *preview.textures[i][j] : *preview.fallback;
            images[j] = {texture.sampler(), texture.imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        }
        for (std::uint32_t frame = 0; frame < kMaxFramesInFlight; ++frame) {
            const auto set = preview.descriptorSets[frame * materialCount + i];
            const VkDescriptorBufferInfo uniform{preview.uniforms[frame]->handle(), 0, sizeof(UniformBufferObject)};
            const VkDescriptorImageInfo whiteDepth{preview.fallback->sampler(), preview.fallback->imageView(),
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            std::array<VkWriteDescriptorSet, 3 + kPreviewTextureBindings.size()> writes{};
            writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1,
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &uniform, nullptr};
            writes[writes.size() - 2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, kSunShadowBinding,
                0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &whiteDepth, nullptr, nullptr};
            writes.back() = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, kSkyCloudFieldsBinding,
                0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &whiteDepth, nullptr, nullptr};
            for (std::size_t j = 0; j < images.size(); ++j) {
                writes[j + 1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, kPreviewTextureBindings[j],
                    0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &images[j], nullptr, nullptr};
            }
            vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
        }
    }
}

void VulkanRenderer::releasePreview(PreviewResources& preview) {
    if (preview.descriptorPool) vkDestroyDescriptorPool(frames.context_->device(), preview.descriptorPool, nullptr);
    preview.descriptorPool = VK_NULL_HANDLE;
    preview.descriptorSets.clear();
    preview.textures.clear();
    preview.fallback.reset();
    preview.indices.reset();
    preview.vertices = {};
    preview.uniforms = {};
}

} // namespace VulkCore
