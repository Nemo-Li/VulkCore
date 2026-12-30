#include "vulkcore/Terrain/Meadow.hpp"

#include "vulkcore/Terrain/MeadowTrees.hpp"
#include <stb_image.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace VulkCore {
using glm::vec2;
using glm::vec3;

Meadow Meadow::readSettings(const std::filesystem::path& file) {
    std::ifstream stream(file);
    if (!stream) throw std::runtime_error("Cannot read meadow recipe: " + file.string());
    const auto values = YAML::Load(stream);
    Meadow recipe{values["seed"].as<std::uint32_t>(), values["trail_width"].as<float>(),
        values["hill_height"].as<float>(), values["groves"].as<int>(),
        values["opening_pitch_degrees"].as<float>(), values["opening_yaw_degrees"].as<float>(0.0f), file.parent_path(), {}};
    if (!(recipe.trailWidth >= 0.5f && recipe.trailWidth <= 6 && recipe.hillHeight >= 0 &&
          recipe.hillHeight <= 16 && recipe.groves >= 0 && recipe.groves <= 100 &&
          recipe.openingPitchDegrees >= -35 && recipe.openingPitchDegrees <= 65 &&
          std::abs(recipe.openingYawDegrees) <= 180)) {
        throw std::runtime_error("Invalid meadow trail, hills, grove count or camera angle");
    }
    return recipe;
}

Meadow Meadow::read(const std::filesystem::path& file) {
    auto recipe = readSettings(file);
    int width = 0, height = 0;
    const auto path = recipe.directory / "cover.png";
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load(path.string().c_str(), &width, &height, nullptr, STBI_rgb_alpha), stbi_image_free);
    if (!pixels || width != 512 || height != 512) {
        throw std::runtime_error("Expected 512 x 512 meadow cover: " + path.string());
    }
    recipe.cover = {{pixels.get(), pixels.get() + width * height * 4},
                    static_cast<unsigned>(width), static_cast<unsigned>(height), false, false};
    return recipe;
}

// The painted cover and these functions share the field's 128 m square.
// Integer coordinates denote texel corners, as in Vulkan's linear sampler.
vec3 Meadow::coverAt(vec2 p) const {
    const float reach = std::max(std::abs(p.x), std::abs(p.y));
    constexpr vec3 openTurf{0.0f, 0.55f, 0.7f};
    if (reach >= 63.0f || cover.empty()) return openTurf;
    const vec2 uv = (p / 128.0f + 0.5f) * vec2(cover.width, cover.height) - 0.5f;
    const auto ij = glm::ivec2(glm::floor(uv));
    const auto texel = [&](int x, int y) {
        const auto u = std::clamp(x, 0, int(cover.width) - 1);
        const auto v = std::clamp(y, 0, int(cover.height) - 1);
        const auto* pixel = cover.data.data() + (v * cover.width + u) * 4;
        return vec3(pixel[0], pixel[1], pixel[2]) / 255.0f;
    };
    const vec2 t = glm::fract(uv);
    vec3 sample = glm::mix(
        glm::mix(texel(ij.x, ij.y), texel(ij.x + 1, ij.y), t.x),
        glm::mix(texel(ij.x, ij.y + 1), texel(ij.x + 1, ij.y + 1), t.x), t.y);
    sample.x = glm::clamp(sample.x + (trailWidth - 2.65f) / 6.0f, 0.0f, 1.0f);
    return glm::mix(sample, openTurf, glm::smoothstep(54.0f, 63.0f, reach));
}

float Meadow::trailOffset(vec2 p) const {
    return p.x - (2.6f * std::sin(p.y * 0.11f + 0.9f) + 0.9f * std::sin(p.y * 0.27f + 2.0f));
}

float Meadow::trailEdge(vec2 p) const {
    return 3.0f * (0.5f - coverAt(p).x);
}

// Keep in step with meadow_field.glsl. The meadow's level clearing sits
// ten metres above the engine datum, matching the saved player spawn.
float Meadow::height(vec2 p) const {
    const float radius = glm::length(p);
    if (radius < 25.0f) return 10.0f;
    const float a = std::atan2(p.y, p.x);
    const float vale = 0.22f + 0.78f * glm::smoothstep(4.0f, 19.0f, std::abs(trailOffset(p)));
    const float roll = 2.3f + 1.5f * std::sin(p.x * 0.085f + 1.1f) * std::cos(p.y * 0.075f - 0.4f)
        + 0.9f * std::sin(p.x * 0.05f - p.y * 0.07f + 2.0f);
    const float hills = 9.0f + 5.0f * std::sin(a * 3.0f + 0.8f)
        + 3.5f * std::sin(a * 5.0f + 2.0f) + 2.0f * std::sin(a * 11.0f + 0.3f);
    return 10.0f + (hillHeight / 8.5f) *
        (glm::smoothstep(25.0f, 52.0f, radius) * roll * vale +
         glm::smoothstep(48.0f, 135.0f, radius) * hills * (0.35f + 0.65f * vale));
}

glm::u8vec4 Meadow::grass(vec2 p) const {
    const auto sample = coverAt(p);
    const auto tone = glm::smoothstep(0.28f, 0.72f, sample.y);
    const float height = (1.0f - glm::smoothstep(0.42f, 0.55f, sample.x)) * (0.30f + 0.62f * sample.z);
    return glm::u8vec4(glm::round(glm::vec4(height * 255.0f,
        glm::mix(vec3(108, 173, 66), vec3(170, 209, 82), tone))));
}

namespace {
// Baked with tools/bake-meadow.mjs. Vertex data stays in the local coordinate
// system of each prototype. The shader's instance lanes hold its field layout.
struct Layer {
    const char* shader;
    bool transparent = false;
};
constexpr Layer layers[]{
    {"rock"}, {"sprigs"}, {"hills"}, {"small"}, {"flowers"}, {"discs"}, {"wings"},
    {"ranges"}, {"woods"}, {"mist", true}, {"collar", true}, {"falls", true},
    {"birds", true}, {"glints", true}, {"drift", true}
};

class FieldReader {
public:
    explicit FieldReader(const std::filesystem::path& file) : stream_(file, std::ios::binary) {
        if (!stream_) throw std::runtime_error("Cannot read field layout: " + file.string());
        stream_.exceptions(std::ios::failbit | std::ios::badbit);
    }

    void load(std::vector<Meadow::Model>& models, const Meadow& recipe, bool detailsOnly = false) {
        check(word() == 0x31444c46 && word() == std::size(layers));
        for (unsigned i = 0; i < std::size(layers); ++i) {
            check(word() == i);
            const auto count = word();
            check(count && count <= 32);
            const std::string shader = std::string("field_") + layers[i].shader;
            // Reuse local prototypes, but keep the disc's sky, hills and mist out of the tiled scene.
            if (detailsOnly && shader != "field_rock" && shader != "field_flowers" && shader != "field_discs" &&
                shader != "field_wings" && shader != "field_birds" && shader != "field_glints" && shader != "field_drift") {
                for (unsigned j = 0; j < count; ++j) readPart(nullptr, recipe, false);
                continue;
            }
            if (!detailsOnly || models.empty()) models.emplace_back().instances.emplace_back(1.0f);
            auto& mesh = models.back().mesh;
            auto& material = mesh.materials.emplace_back();
            material.name = "Meadow / " + shader.substr(6);
            material.shaderConfiguration.shader(ShaderStage::Vertex) = shader + ".vert";
            material.shaderConfiguration.shader(ShaderStage::Fragment) = shader + ".frag";
            material.doubleSided = shader != "field_rock" && shader != "field_collar";
            if (layers[i].transparent) {
                material.blendMode = MaterialData::BlendMode::AlphaBlend;
                material.depthWrite = false;
            }
            if (shader == "field_rock") {
                material.texturePath = recipe.directory / "rock.png";
                material.normalTexturePath = recipe.directory / "rockface.png";
            } else if (shader == "field_drift" || shader == "field_wings" || shader == "field_glints") {
                material.texturePath = recipe.directory / "life.png";
            }
            for (unsigned j = 0; j < count; ++j) {
                readPart(&mesh, recipe, shader == "field_rock" || shader == "field_collar");
            }
            // Animated layers wrap about the eye or move well beyond the small
            // prototype. Include their motion, not just the undeformed vertices.
            const bool distant = shader == "field_ranges" || shader == "field_woods" ||
                shader == "field_mist" || shader == "field_birds" || shader == "field_falls";
            const float radius = distant ? 400.f : shader == "field_hills" || shader == "field_small" ||
                shader == "field_drift" ? 240.f : 72.f;
            mesh.hierarchy.hasBounds = true;
            mesh.hierarchy.boundsMinimum = {-radius, distant ? -30.f : 5.f, -radius};
            mesh.hierarchy.boundsMaximum = {radius, distant ? 135.f : 48.f, radius};
        }
    }

private:
    std::ifstream stream_;
    std::size_t remaining_ = 400000; // total prototype vertices and instances
    static void check(bool valid) {
        if (!valid) throw std::runtime_error("Invalid meadow field layout");
    }

    std::uint32_t word() {
        std::uint32_t value;
        stream_.read(reinterpret_cast<char*>(&value), sizeof(value));
        return value;
    }

    void readPart(MeshData* target, const Meadow& recipe, bool rock) {
        const auto vertices = word(), vertexWidth = word(), indices = word();
        const auto instances = word(), instanceWidth = word(), shadow = word();
        check(vertices && vertices <= 65535 && vertexWidth >= 3 && vertexWidth <= 12 &&
              indices && indices % 3 == 0 && indices <= vertices * 12 &&
              instances && instances <= 20000 && instanceWidth <= 20 && instanceWidth % 4 == 0 &&
              (instanceWidth || instances == 1) && (!rock || instanceWidth == 20) &&
              vertices + instances <= remaining_ && shadow <= 1);
        remaining_ -= vertices + instances;
        if (!target) {
            const auto bytes = (vertices * vertexWidth + instances * instanceWidth) * sizeof(float) +
                indices * sizeof(std::uint16_t);
            stream_.seekg(static_cast<std::streamoff>(bytes), std::ios::cur);
            return;
        }
        auto& mesh = *target;
        auto& part = mesh.parts.emplace_back();
        part.materialIndex = static_cast<unsigned>(mesh.materials.size() - 1);
        const auto first = static_cast<unsigned>(mesh.vertices.size());
        part.firstIndex = static_cast<unsigned>(mesh.indices.size());
        part.indexCount = indices;
        part.castsShadow = shadow != 0;
        part.instances = {first + vertices, instances};
        mesh.vertices.resize(first + vertices + instances);
        // Field prototypes and instances share the resident vertex allocation.
        // The longest instance records are four matrix columns plus a vec4.
        static_assert(std::is_trivially_copyable_v<Vertex> && offsetof(Vertex, color) == 32 &&
                      offsetof(Vertex, boneWeights) == sizeof(glm::mat4) && sizeof(glm::mat4) == 64);
        auto readRecords = [&](unsigned start, unsigned count, unsigned width) {
            std::vector<float> data(count * width);
            if (data.empty()) return;
            stream_.read(reinterpret_cast<char*>(data.data()), data.size() * sizeof(float));
            check(std::all_of(data.begin(), data.end(), [](float v) { return std::isfinite(v); }));
            for (unsigned i = 0; i < count; ++i) {
                float* record = data.data() + i * width;
                if (start == part.instances.first && rock) {
                    // The shader uses sea level as zero. Keep the sunk fraction
                    // of the footprint when changing the recipe's hill height.
                    record[13] *= recipe.hillHeight / 8.5f;
                }
                std::memcpy(&mesh.vertices[start + i], record, width * sizeof(float));
            }
        };
        readRecords(first, vertices, vertexWidth);
        std::vector<std::uint16_t> local(indices);
        stream_.read(reinterpret_cast<char*>(local.data()), indices * sizeof(std::uint16_t));
        for (auto index : local) {
            check(index < vertices);
            mesh.indices.push_back(first + index);
        }
        readRecords(part.instances.first, instances, instanceWidth);
    }
};
} // namespace

MeshData Meadow::detailPrototypes() const {
    std::vector<Model> models;
    FieldReader(directory / "field.bin").load(models, *this, true);
    return std::move(models.front().mesh);
}

std::vector<Meadow::Model> Meadow::populate(const TerrainScene& terrain) const {
    if (!terrain.isMeadow()) throw std::invalid_argument("Expected meadow terrain");
    std::vector<Model> models;
    models.reserve(1 + std::size(layers));
    MeadowTrees::append(models, *this, directory / "leaves.png");
    FieldReader(directory / "field.bin").load(models, *this);
    return models;
}

void Meadow::appendColliders(TerrainMeshData& geometry, std::span<const Model> models) {
    TerrainChunkMesh solids;
    solids.indexOffset = geometry.indices.size();
    solids.boundsMinimum = vec3(std::numeric_limits<float>::max());
    solids.boundsMaximum = -solids.boundsMinimum;
    // Copy only referenced vertices. Omit the canopy, small scree, contact
    // shadows and the decorative layers from the terrain BVH.
    for (const auto& model : models) {
        const auto& mesh = model.mesh;
        std::vector<unsigned> remap;
        const auto append = [&](unsigned first, unsigned count, const glm::mat4& transform) {
            const auto begin = mesh.indices.begin() + first;
            const auto end = begin + count;
            const auto [lo, hi] = std::minmax_element(begin, end);
            remap.assign(*hi - *lo + 1, ~0u);
            for (auto it = begin; it != end; ++it) {
                auto& index = remap[*it - *lo];
                if (index == ~0u) {
                    index = static_cast<unsigned>(geometry.vertices.size());
                    auto& v = geometry.vertices.emplace_back();
                    v.position = vec3(transform * glm::vec4(mesh.vertices[*it].position, 1));
                    solids.boundsMinimum = glm::min(solids.boundsMinimum, v.position);
                    solids.boundsMaximum = glm::max(solids.boundsMaximum, v.position);
                }
                geometry.indices.push_back(index);
            }
        };
        if (model.solidIndices) {
            for (const auto& transform : model.instances) append(0, model.solidIndices, transform);
        }
        for (const auto& part : mesh.parts) {
            if (!part.instances.count || mesh.materials[part.materialIndex].shaderConfiguration
                .shader(ShaderStage::Fragment) != "field_rock.frag") continue;
            for (unsigned i = 0; i < part.instances.count; ++i) {
                const auto& instance = mesh.vertices[part.instances.first + i];
                glm::mat4 transform;
                std::memcpy(&transform, &instance, sizeof(transform));
                if (instance.boneWeights.x < 0.16f) continue; // rock height in the fifth lane
                transform[3].y += 10.0f;
                append(part.firstIndex, part.indexCount, transform);
            }
        }
    }
    solids.indexCount = geometry.indices.size() - solids.indexOffset;
    if (solids.indexCount) geometry.chunks.push_back(solids);
}
} // namespace VulkCore
