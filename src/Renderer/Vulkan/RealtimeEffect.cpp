#include "RealtimeEffect.hpp"

#include <bit>
#include <cstring>
#include <fstream>
#include <stb_image.h>

namespace VulkCore {
using namespace effect_detail;
namespace {

class Reader {
public:
    explicit Reader(const std::filesystem::path& path) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        require(!ec && size > 0 && size <= 128u * 1024 * 1024, "Cannot open effect package or package exceeds 128 MiB.");
        bytes_.resize(size);
        std::ifstream file(path, std::ios::binary);
        require(bool(file.read(reinterpret_cast<char*>(bytes_.data()), bytes_.size())), "Cannot read effect package.");
    }
    unsigned uint(unsigned limit = std::numeric_limits<unsigned>::max()) {
        const auto data = take(4);
        const auto value = (unsigned(data[0]) | unsigned(data[1]) << 8 | unsigned(data[2]) << 16 | unsigned(data[3]) << 24);
        require(value <= limit);
        return value;
    }
    float number() {
        const auto value = std::bit_cast<float>(uint());
        require(std::isfinite(value));
        return value;
    }
    glm::vec3 vec3() {
        const auto x = number(), y = number(), z = number();
        return {x, y, z};
    }
    std::span<const std::uint8_t> blob(unsigned limit) { return take(uint(limit)); }
    std::string string(unsigned limit) {
        auto value = blob(limit);
        return {reinterpret_cast<const char*>(value.data()), value.size()};
    }
    bool finished() const { return offset_ == bytes_.size(); }
    std::size_t remaining() const { return bytes_.size() - offset_; }
private:
    std::span<const std::uint8_t> take(std::size_t size) {
        require(size <= remaining());
        auto part = std::span(bytes_).subspan(offset_, size);
        offset_ += size;
        return part;
    }
    std::vector<std::uint8_t> bytes_;
    std::size_t offset_ = 0;
};

std::unique_ptr<Buffer> upload(VulkanContext& context, const void* data, std::size_t size, VkBufferUsageFlags usage) {
    auto buffer = std::make_unique<Buffer>(context, size, usage, kHostMemory);
    buffer->upload(data, size);
    return buffer;
}

VkShaderModule readModule(VulkanContext& context, Reader& reader) {
    const auto bytes = reader.blob(1024 * 1024);
    require(bytes.size() >= 20 && bytes.size() % 4 == 0, "Invalid effect SPIR-V module size.");
    std::vector<std::uint32_t> words(bytes.size() / 4);
    std::memcpy(words.data(), bytes.data(), bytes.size());
    require(words[0] == 0x07230203 && words[1] == 0x10000 && words[4] == 0, "Invalid effect SPIR-V header.");
    for (std::size_t i = 5; i < words.size();) {
        const auto size = words[i] >> 16;
        require(size && size <= words.size() - i, "Invalid effect SPIR-V instruction.");
        i += size;
    }
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes.size();
    info.pCode = words.data();
    VkShaderModule module{};
    require(vkCreateShaderModule(context.device(), &info, nullptr, &module) == VK_SUCCESS,
        "Failed to create Vulkan effect shader module.");
    return module;
}

void readLayer(VulkanContext& context, Reader& reader, Layer& layer, unsigned textureCount, unsigned& particleBudget) {
    layer.kind = reader.uint(Post);
    layer.flags = reader.uint(31);
    layer.start = reader.number();
    layer.duration = reader.number();
    require(layer.start >= 0 && layer.start <= 120 && layer.duration > 0 && layer.duration <= 120);
    layer.softness = reader.number();
    layer.style = reader.number();
    layer.continuous = reader.number();
    layer.cycle = reader.number();
    layer.emissionWindow = reader.number();
    layer.tint = reader.vec3();
    layer.secondary = reader.vec3();
    layer.shape = reader.uint(6);
    layer.horizontal = reader.uint(1) != 0;
    layer.path = reader.uint(3);
    layer.segments = reader.uint(1024);
    layer.ribbonHeight = reader.number();
    layer.turns = reader.number();
    layer.speed = reader.number();
    layer.tail = reader.number();
    layer.jitter = reader.number();
    layer.salt = reader.number();
    layer.lightDistance = reader.number();
    layer.lightDecay = reader.number();
    for (auto& texture : layer.textures) texture = reader.uint(textureCount);
    for (auto& value : layer.uniforms.values) value = reader.number();
    std::array<bool, kTrackCount + kParameters> seen{};
    const auto tracks = reader.uint(kTrackCount + (kParameters - kCustomStart) / 4);
    for (unsigned i = 0; i < tracks; ++i) {
        const auto slot = reader.uint(kTrackCount + kParameters - 1);
        require(!seen[slot]);
        seen[slot] = true;
        if (slot >= kTrackCount) {
            const auto value = slot - kTrackCount;
            require(value >= kCustomStart && value % 4 == 0);
            layer.animatedCustom.push_back(value);
        }
        auto& curve = layer.tracks[slot];
        curve.base = reader.number();
        curve.mode = reader.uint(2);
        curve.keys.resize(reader.uint(1024));
        float previous = -std::numeric_limits<float>::infinity();
        for (auto& key : curve.keys) {
            key = {reader.number(), reader.number()};
            require(key.x > previous);
            previous = key.x;
        }
    }
    require(std::all_of(seen.begin(), seen.begin() + kTrackCount, [](bool value) { return value; }));
    if (layer.kind == Light) return;
    if (layer.kind == Particles) {
        for (auto& entry : layer.uniforms.life) entry = {reader.number(), reader.number(), 1.0f, 1.0f};
    }
    for (auto& module : layer.modules) module = readModule(context, reader);
    const auto vertexCount = reader.uint(500000);
    require(vertexCount && vertexCount <= reader.remaining() / sizeof(EffectVertex));
    std::vector<EffectVertex> vertices(vertexCount);
    for (auto& vertex : vertices) {
        vertex.position = reader.vec3();
        vertex.normal = reader.vec3();
        vertex.uv = {reader.number(), reader.number()};
    }
    if (layer.kind == Ribbon) {
        require(layer.segments && vertices.size() == 2 * (layer.segments + 1));
        layer.ribbonVertices = std::move(vertices);
    } else {
        layer.geometry = upload(context, vertices.data(), vertices.size() * sizeof(EffectVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }
    layer.indexCount = reader.uint(3000000);
    const unsigned group = (layer.flags & Wireframe) && layer.kind != Post ? 2 : 3;
    require(layer.indexCount > 0 && layer.indexCount % group == 0 && layer.indexCount <= reader.remaining() / sizeof(unsigned));
    std::vector<std::uint32_t> indices(layer.indexCount);
    for (auto& index : indices) index = reader.uint(vertexCount - 1);
    layer.indices = upload(context, indices.data(), indices.size() * sizeof(indices[0]), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
    const auto instances = reader.uint(particleBudget);
    require((instances > 0) == (layer.kind == Particles));
    if (instances) {
        particleBudget -= instances;
        layer.instanceCount = instances;
        std::vector<float> data(instances * 11);
        for (auto& value : data) value = reader.number();
        layer.particles = upload(context, data.data(), data.size() * sizeof(float), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    }
}

VkPipeline createEffectPipeline(VkDevice device, VkPipelineLayout layout, VkRenderPass pass, const Layer& layer) {
    const bool post = layer.kind == Post;
    const bool particle = layer.kind == Particles;
    const std::array stages{
        VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
            VK_SHADER_STAGE_VERTEX_BIT, layer.modules[0], "main", nullptr},
        VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
            VK_SHADER_STAGE_FRAGMENT_BIT, layer.modules[1], "main", nullptr}
    };
    const std::array bindings{
        VkVertexInputBindingDescription{0, sizeof(EffectVertex), VK_VERTEX_INPUT_RATE_VERTEX},
        VkVertexInputBindingDescription{1, 11 * sizeof(float), VK_VERTEX_INPUT_RATE_INSTANCE}
    };
    const std::array attributes{
        VkVertexInputAttributeDescription{0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(EffectVertex, position)},
        VkVertexInputAttributeDescription{1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(EffectVertex, normal)},
        VkVertexInputAttributeDescription{2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(EffectVertex, uv)},
        VkVertexInputAttributeDescription{3, 1, VK_FORMAT_R32G32B32_SFLOAT, 0},
        VkVertexInputAttributeDescription{4, 1, VK_FORMAT_R32G32B32_SFLOAT, 12},
        VkVertexInputAttributeDescription{5, 1, VK_FORMAT_R32_SFLOAT, 24},
        VkVertexInputAttributeDescription{6, 1, VK_FORMAT_R32_SFLOAT, 28},
        VkVertexInputAttributeDescription{7, 1, VK_FORMAT_R32_SFLOAT, 32},
        VkVertexInputAttributeDescription{8, 1, VK_FORMAT_R32_SFLOAT, 36},
        VkVertexInputAttributeDescription{9, 1, VK_FORMAT_R32_SFLOAT, 40}
    };
    VkPipelineVertexInputStateCreateInfo vertex{};
    vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex.vertexBindingDescriptionCount = particle ? 2 : 1;
    vertex.pVertexBindingDescriptions = bindings.data();
    vertex.vertexAttributeDescriptionCount = particle ? static_cast<std::uint32_t>(attributes.size()) : 3;
    vertex.pVertexAttributeDescriptions = attributes.data();
    VkPipelineInputAssemblyStateCreateInfo assembly{};
    assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    assembly.topology = !post && (layer.flags & Wireframe) ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo samples{};
    samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = !post;
    depth.depthWriteEnable = !post && (layer.flags & DepthWrite);
    depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    const bool add = layer.flags & Additive;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.blendEnable = !post;
    attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    attachment.dstColorBlendFactor = add ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment.srcAlphaBlendFactor = add ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE;
    attachment.dstAlphaBlendFactor = add ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &attachment;
    const std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0,
        static_cast<std::uint32_t>(dynamicStates.size()), dynamicStates.data()};
    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = static_cast<std::uint32_t>(stages.size());
    info.pStages = stages.data();
    info.pVertexInputState = &vertex;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &samples;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = layout;
    info.renderPass = pass;
    VkPipeline pipeline = VK_NULL_HANDLE;
    require(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) == VK_SUCCESS,
        "Failed to create Vulkan effect pipeline. Check the shader interface and device capabilities.");
    return pipeline;
}

} // namespace

RealtimeEffect::~RealtimeEffect() {
    const auto device = context_.device();
    destroyPipelines();
    vkDestroyDescriptorPool(device, pool, nullptr);
    vkDestroyPipelineLayout(device, layout, nullptr);
    vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
    for (const auto& layer : layers) for (auto module : layer.modules) vkDestroyShaderModule(device, module, nullptr);
}

void RealtimeEffect::load() {
    Reader reader(path);
    require(reader.string(64) == "VulkCoreRealtimeEffect",
        "Select a .vfx3d file exported by Effects Studio.");
    const auto version = reader.uint();
    require(version == 1 || version == 2, "Unsupported .vfx3d version.");
    name = reader.string(1024);
    duration = reader.number();
    require(duration >= 0.1f && duration <= 120);
    loop = reader.uint(1) != 0;
    seed = reader.number();
    bloom = reader.uint(1) != 0;
    bloomStrength = reader.number();
    bloomThreshold = reader.number();
    bloomRadius = reader.number();
    require(bloomStrength >= 0 && bloomThreshold >= 0 && bloomRadius >= 0 && bloomRadius <= 1);
    if (version >= 2) {
        previewPosition = reader.vec3();
        previewTarget = reader.vec3();
        previewFov = reader.number();
        previewAspect = reader.number();
        const float distance = glm::distance(previewPosition, previewTarget);
        require(distance >= 0.001f && distance <= 10000.0f &&
            previewFov > 0.0f && previewFov < 179.0f &&
            previewAspect >= 0.01f && previewAspect <= 100.0f, "Invalid effect preview camera.");
    }
    const auto textureCount = reader.uint(100);
    std::uint64_t pixels = 0;
    for (unsigned i = 0; i < textureCount; ++i) {
        const auto colorSpace = reader.uint(1) ? TextureColorSpace::Srgb : TextureColorSpace::Linear;
        auto bytes = reader.blob(96 * 1024 * 1024);
        int width = 0, height = 0, channels = 0;
        require(stbi_info_from_memory(bytes.data(), int(bytes.size()), &width, &height, &channels) &&
            width > 0 && height > 0 && width <= 8192 && height <= 8192, "Invalid effect texture dimensions.");
        pixels += std::uint64_t(width) * height;
        require(pixels <= 64 * 1024 * 1024, "Effect texture pixel budget exceeded.");
        constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        textures.push_back(std::make_unique<Texture>(context_, std::vector(bytes.begin(), bytes.end()), colorSpace, clamp));
    }
    layers.resize(reader.uint(48));
    require(!layers.empty());
    unsigned particleBudget = 20000;
    for (auto& layer : layers) readLayer(context_, reader, layer, textureCount, particleBudget);
    require(reader.finished());
    createDescriptors();
}

bool RealtimeEffect::hasPost() const {
    return std::any_of(layers.begin(), layers.end(), [](const auto& layer) { return layer.kind == Post; });
}

void RealtimeEffect::destroyPipelines() {
    for (auto& layer : layers) {
        if (!layer.pipeline) continue;
        vkDestroyPipeline(context_.device(), layer.pipeline, nullptr);
        layer.pipeline = VK_NULL_HANDLE;
    }
}

void RealtimeEffect::preparePipelines(VkRenderPass geometryPass, VkRenderPass postPass) {
    for (auto& layer : layers) {
        if (layer.pipeline || layer.kind == Light) continue;
        const auto pass = layer.kind == Post ? postPass : geometryPass;
        if (pass) layer.pipeline = createEffectPipeline(context_.device(), layout, pass, layer);
    }
}

void RealtimeEffect::draw(VkCommandBuffer commands, Layer& layer, std::size_t frameIndex, VkBuffer scene,
          const VkDescriptorImageInfo& depth, const VkDescriptorImageInfo& color,
          const Texture& white) const {
    auto& frame = layer.frames[frameIndex];
    std::array<VkDescriptorBufferInfo, 2> buffers{{
        {scene, 0, sizeof(UniformBufferObject)}, {frame.uniform->handle(), 0, sizeof(LayerUniform)}
    }};
    const auto imageInfo = [&](unsigned id) {
        const auto& texture = id ? *textures[id - 1] : white;
        return VkDescriptorImageInfo{texture.sampler(), texture.imageView(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    };
    std::array<VkDescriptorImageInfo, 8> images{
        imageInfo(layer.textures[0]), depth, imageInfo(layer.textures[1]), imageInfo(layer.textures[2]),
        imageInfo(layer.textures[3]), imageInfo(layer.textures[4]), color, imageInfo(0)
    };
    std::array<VkWriteDescriptorSet, 10> writes{};
    for (unsigned i = 0; i < writes.size(); ++i) {
        auto& write = writes[i];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = frame.set;
        write.dstBinding = i;
        write.descriptorCount = 1;
        write.descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        if (i < 2) write.pBufferInfo = &buffers[i];
        else write.pImageInfo = &images[i - 2];
    }
    vkUpdateDescriptorSets(context_.device(), static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
    const auto vertex = frame.ribbon ? frame.ribbon->handle() : layer.geometry->handle();
    const std::array vertexBuffers{vertex, layer.particles ? layer.particles->handle() : VK_NULL_HANDLE};
    constexpr std::array<VkDeviceSize, 2> offsets{};
    vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layer.pipeline);
    vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &frame.set, 0, nullptr);
    vkCmdBindVertexBuffers(commands, 0, layer.particles ? 2 : 1, vertexBuffers.data(), offsets.data());
    vkCmdBindIndexBuffer(commands, layer.indices->handle(), 0, VK_INDEX_TYPE_UINT32);
    vkCmdDrawIndexed(commands, layer.indexCount, layer.instanceCount, 0, 0, 0);
}

void RealtimeEffect::createDescriptors() {
    const auto visible = std::count_if(layers.begin(), layers.end(), [](const auto& l) { return l.kind != Light; });
    if (!visible) return;
    const auto device = context_.device();
    std::array<VkDescriptorSetLayoutBinding, 10> bindings{};
    for (unsigned i = 0; i < bindings.size(); ++i) {
        bindings[i] = {i, i < 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            1, kStages, nullptr};
    }
    const VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0,
        static_cast<std::uint32_t>(bindings.size()), bindings.data()};
    require(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout) == VK_SUCCESS, "Failed to create effect set layout.");
    const VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &setLayout, 0, nullptr};
    require(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout) == VK_SUCCESS, "Failed to create effect pipeline layout.");
    const auto setCount = std::uint32_t(visible * kMaxFramesInFlight);
    const std::array sizes{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, setCount * 2},
        VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, setCount * 8}};
    const VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, setCount,
        static_cast<std::uint32_t>(sizes.size()), sizes.data()};
    require(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool) == VK_SUCCESS, "Failed to create effect descriptor pool.");
    const std::vector layouts(setCount, setLayout);
    std::vector<VkDescriptorSet> sets(setCount);
    const VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, setCount, layouts.data()};
    require(vkAllocateDescriptorSets(device, &allocate, sets.data()) == VK_SUCCESS, "Failed to allocate effect descriptors.");
    unsigned i = 0;
    for (auto& layer : layers) {
        if (layer.kind == Light) continue;
        for (auto& frame : layer.frames) {
            frame.set = sets[i++];
            frame.uniform = std::make_unique<Buffer>(context_, sizeof(LayerUniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, kHostMemory);
            if (layer.kind == Ribbon) frame.ribbon = std::make_unique<Buffer>(context_,
                layer.ribbonVertices.size() * sizeof(EffectVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, kHostMemory);
        }
    }
}

} // namespace VulkCore
