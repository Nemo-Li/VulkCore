#include "vulkcore/Renderer/Vulkan/VulkanRenderer.hpp"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>

namespace VulkCore {
namespace {

struct SkinSource {
    glm::vec4 position, normal;
    glm::uvec4 joints;
    glm::vec4 weights;
};
struct Dispatch {
    std::uint32_t firstSource, firstMatrix, firstFloat, vertexCount;
};
constexpr std::uint32_t groupSize = 128;
static_assert(sizeof(SkinSource) == 64 && offsetof(SkinSource, joints) == 32);
static_assert(sizeof(SkinMatrix) == 128 && offsetof(SkinMatrix, normal) == 64);
static_assert(sizeof(Vertex) == 24 * sizeof(float) && offsetof(Vertex, position) == 0 &&
              offsetof(Vertex, normal) == 3 * sizeof(float));

// Filter influences once using the same per-instance limits as CPU skinning.
// Unweighted geometry uses its flattened bind pose, not mesh-local coordinates.
SkinSource packSource(const Vertex& src, const Vertex& bind, const SkeletalAnimationInstance& instance) {
    SkinSource out{glm::vec4(src.position, 1), glm::vec4(src.normal, 0), {}, {}};
    float total = 0;
    for (int j = 0; j < 4; ++j) {
        const int index = src.boneIndices[j];
        if (src.boneWeights[j] <= 0 || index < 0 || std::uint32_t(index) < instance.boneStart) continue;
        const auto local = std::uint32_t(index) - instance.boneStart;
        if (local >= instance.boneCount) continue;
        out.joints[j] = local;
        out.weights[j] = src.boneWeights[j];
        total += out.weights[j];
    }
    if (total <= std::numeric_limits<float>::epsilon()) {
        out = {glm::vec4(bind.position, 1), glm::vec4(bind.normal, 0), {}, {}};
    } else if (out.weights.x >= 0.999f && src.boneWeights.y <= 0 &&
               src.boneWeights.z <= 0 && src.boneWeights.w <= 0) {
        out.weights.x = 1;
    }
    return out;
}

void requireSuccess(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(operation);
}

} // namespace

// Descriptor sets reference a particular mesh. Retire them with that mesh,
// including when an incremental load replaces it while frames are in flight.
struct SkinningResources {
    struct Range {
        Dispatch dispatch{};
        std::uint32_t boneStart{}, boneCount{};
        std::array<VkDescriptorSet, kMaxFramesInFlight> sets{};
    };
    std::map<std::uint32_t, Range> ranges;
    std::unique_ptr<Buffer> sources;
    std::array<std::unique_ptr<Buffer>, kMaxFramesInFlight> palettes;
    VkDevice device{};
    VkDescriptorSetLayout setLayout{};
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};

    ~SkinningResources() {
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyPipelineLayout(device, layout, nullptr);
        vkDestroyDescriptorPool(device, pool, nullptr);
        vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
    }
};

void VulkanRenderer::prepareSkinning(const MeshData& mesh) {
    auto& candidate = uploads.candidate;
    if (!candidate.residentVertices || !frames.context_->graphicsQueueSupportsCompute() ||
        mesh.skeletalAnimationInstances.empty() || mesh.skinSourceVertices.size() != mesh.vertices.size() ||
        mesh.bindPoseVertices.size() != mesh.vertices.size()) return;

    auto& context = *frames.context_;
    const auto device = context.device();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(context.physicalDevice(), &properties);
    const auto& limits = properties.limits;
    const auto alignment = limits.minStorageBufferOffsetAlignment;
    auto resources = std::make_shared<SkinningResources>();
    auto& skin = *resources;
    skin.device = device;

    // Bind only the animated interval of the output. The entire terrain mesh
    // can exceed maxStorageBufferRange even when each actor fits comfortably.
    std::size_t vertices = 0, matrices = 0;
    for (const auto& instance : mesh.skeletalAnimationInstances) {
        if (!instance.vertexCount || !instance.boneCount || !instance.animationCount) continue;
        const VkDeviceSize start = sizeof(Vertex) * VkDeviceSize(instance.vertexStart);
        const VkDeviceSize bytes = sizeof(Vertex) * VkDeviceSize(instance.vertexCount);
        if (start + bytes > candidate.residentVertices->size() ||
            start % alignment + bytes > limits.maxStorageBufferRange ||
            std::size_t(instance.boneStart) + instance.boneCount > mesh.skeletonBones.size() ||
            (instance.vertexCount - 1) / groupSize >= limits.maxComputeWorkGroupCount[0]) return;
        auto [it, inserted] = skin.ranges.try_emplace(instance.vertexStart);
        if (!inserted) return;
        auto& range = it->second;
        range.dispatch = {std::uint32_t(vertices), 0, std::uint32_t(start % alignment / sizeof(float)),
                          instance.vertexCount};
        range.boneStart = instance.boneStart;
        range.boneCount = instance.boneCount;
        vertices += instance.vertexCount;
        matrices += instance.boneCount;
        if (vertices > limits.maxStorageBufferRange / sizeof(SkinSource) ||
            matrices > limits.maxStorageBufferRange / sizeof(SkinMatrix)) return;
    }
    if (skin.ranges.empty()) return;
    std::size_t end = 0;
    for (const auto& [start, range] : skin.ranges) {
        if (start < end) return; // Overlapping animation ranges need ordered CPU updates.
        end = std::size_t(start) + range.dispatch.vertexCount;
    }

    try {
        const auto shader = shaderModule("shader_skinning.comp");
        const VkDeviceSize sourceBytes = vertices * sizeof(SkinSource);
        const VkDeviceSize paletteBytes = matrices * sizeof(SkinMatrix);
        {
            std::vector<SkinSource> data;
            data.reserve(vertices);
            for (const auto& instance : mesh.skeletalAnimationInstances) {
                if (!instance.boneCount || !instance.animationCount) continue;
                for (std::size_t i = 0; i < instance.vertexCount; ++i) {
                    const auto v = instance.vertexStart + i;
                    data.push_back(packSource(mesh.skinSourceVertices[v], mesh.bindPoseVertices[v], instance));
                }
            }
            Buffer staging(context, sourceBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            staging.upload(data.data(), sourceBytes);
            skin.sources = std::make_unique<Buffer>(context, sourceBytes,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            context.copyBuffer(staging.handle(), skin.sources->handle(), sourceBytes);
        }
        for (auto& palette : skin.palettes) {
            palette = std::make_unique<Buffer>(context, paletteBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }

        std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
        for (std::uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = std::uint32_t(bindings.size());
        setInfo.pBindings = bindings.data();
        requireSuccess(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &skin.setLayout), "skin set layout");
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Dispatch)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &skin.setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        requireSuccess(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &skin.layout), "skin pipeline layout");
        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = shader;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = skin.layout;
        requireSuccess(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &skin.pipeline),
            "skin compute pipeline");

        const auto count = std::uint32_t(skin.ranges.size() * kMaxFramesInFlight);
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count * setInfo.bindingCount};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = count;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        requireSuccess(vkCreateDescriptorPool(device, &poolInfo, nullptr, &skin.pool), "skin descriptor pool");
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = skin.pool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &skin.setLayout;
        for (auto& [first, range] : skin.ranges) {
            const VkDeviceSize start = VkDeviceSize(first) * sizeof(Vertex);
            const VkDeviceSize bytes = VkDeviceSize(range.dispatch.vertexCount) * sizeof(Vertex);
            for (std::size_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
                auto& set = range.sets[slot];
                requireSuccess(vkAllocateDescriptorSets(device, &allocate, &set), "skin descriptor set");
                const std::array<VkDescriptorBufferInfo, 3> buffers{{
                    {skin.sources->handle(), 0, sourceBytes},
                    {skin.palettes[slot]->handle(), 0, paletteBytes},
                    {candidate.residentVertices->handle(), start - start % alignment, bytes + start % alignment}
                }};
                std::array<VkWriteDescriptorSet, 3> writes{};
                for (std::uint32_t i = 0; i < writes.size(); ++i) {
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = set;
                    writes[i].dstBinding = i;
                    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                    writes[i].descriptorCount = 1;
                    writes[i].pBufferInfo = &buffers[i];
                }
                vkUpdateDescriptorSets(device, std::uint32_t(writes.size()), writes.data(), 0, nullptr);
            }
        }
        candidate.skinning = std::move(resources);
    } catch (const std::runtime_error& error) {
        std::cerr << "Using CPU skinning: " << error.what() << '\n';
    }
}

bool VulkanRenderer::canSkin(const SkeletalAnimationInstance& instance) const {
    if (!uploads.skinning) return false;
    const auto& ranges = uploads.skinning->ranges;
    const auto it = ranges.find(instance.vertexStart);
    return it != ranges.end() && it->second.dispatch.vertexCount == instance.vertexCount &&
        it->second.boneStart == instance.boneStart && it->second.boneCount == instance.boneCount;
}

void VulkanRenderer::recordSkinning(VkCommandBuffer commands, const RenderPacket& packet) {
    if (packet.skinning.empty()) return;
    auto& skin = *uploads.skinning;
    const auto slot = frames.currentFrame_;
    // The slot fence protects CPU palette writes. The shared vertex buffer
    // needs separate ordering across draws, bind-pose copies and compute.
    skin.palettes[slot]->upload(packet.skinMatrices.data(), packet.skinMatrices.size_bytes());
    VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = uploads.residentVertices->handle();
    barrier.size = VK_WHOLE_SIZE;
    barrier.srcAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 0, nullptr, 1, &barrier, 0, nullptr);

    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, skin.pipeline);
    for (const auto& job : packet.skinning) {
        const auto& range = skin.ranges.at(job.firstVertex);
        if (std::size_t(job.firstMatrix) + range.boneCount > packet.skinMatrices.size())
            throw std::logic_error("Incomplete skinning palette");
        auto dispatch = range.dispatch;
        dispatch.firstMatrix = job.firstMatrix;
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, skin.layout, 0, 1, &range.sets[slot], 0, nullptr);
        vkCmdPushConstants(commands, skin.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(dispatch), &dispatch);
        vkCmdDispatch(commands, (dispatch.vertexCount + groupSize - 1) / groupSize, 1, 1);
    }
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        0, 0, nullptr, 1, &barrier, 0, nullptr);
}

} // namespace VulkCore
