#include "vulkcore/Terrain/Meadow.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <random>
#include <stdexcept>

namespace VulkCore {
using glm::vec2;
using glm::vec3;

Meadow Meadow::read(const std::filesystem::path& file) {
    std::ifstream stream(file);
    if (!stream) throw std::runtime_error("Cannot read meadow recipe: " + file.string());
    const auto values = YAML::Load(stream);
    Meadow recipe{values["seed"].as<std::uint32_t>(), values["trail_width"].as<float>(),
        values["hill_height"].as<float>(), values["groves"].as<int>(),
        values["opening_pitch_degrees"].as<float>()};
    if (!(recipe.trailWidth >= 0.5f && recipe.trailWidth <= 6 && recipe.hillHeight >= 0 &&
          recipe.hillHeight <= 16 && recipe.groves >= 0 && recipe.groves <= 100 &&
          recipe.openingPitchDegrees >= -35 && recipe.openingPitchDegrees <= 65)) {
        throw std::runtime_error("Invalid meadow trail, hills, grove count or camera pitch");
    }
    return recipe;
}

float Meadow::trailOffset(vec2 p) const {
    float z = -p.y;
    return p.x - (3.8f * std::sin(z * 0.151f) - 1.45f * std::sin(z * 0.286f)
                  + 4.4f * std::sin(z * 0.078f) * glm::smoothstep(14.0f, 42.0f, std::abs(z)));
}

float Meadow::height(vec2 p) const {
    const float r = glm::length(p);
    const float valley = glm::smoothstep(1.5f, 32.0f, std::abs(trailOffset(p)));
    const float rolls = 0.48f + 0.25f * std::sin(p.x * 0.105f + p.y * 0.072f)
        + 0.18f * std::cos(p.y * 0.19f - p.x * 0.037f) + 0.09f * std::sin(p.x * 0.32f);
    const float hills = hillHeight * glm::smoothstep(3.0f, 38.0f, r) * (0.22f + valley) * rolls;
    const float a = std::atan2(p.x, -p.y);
    const float peaks = 25 + 8 * std::sin(a * 9) + 6 * std::cos(a * 17 + 1.8f)
        + 3 * std::sin(a * 32) + 1.7f * std::cos(a * 66)
        + 1.8f * std::abs(std::sin(a * 98 + r * 0.17f)) + 0.68f * std::sin(a * 178);
    const float ridge = glm::smoothstep(69.0f, 150.0f, r + 10 * std::sin(a * 7)) * peaks;
    const float outcrop = glm::smoothstep(70.0f, 100.0f, r) * (1 - glm::smoothstep(100.0f, 130.0f, r))
        * (7 + 8 * std::sin(11*a) + 5 * std::cos(21*a + 2.4f));
    const float valleyFloor = 10 + 0.28f * std::sin(p.x * 0.33f) * std::sin(p.y * 0.27f);
    return valleyFloor + hills + ridge + std::max(outcrop, 0.0f);
}

glm::u8vec4 Meadow::grass(vec2 p) const {
    const float warmth = 0.5f + 0.25f * std::sin(0.28f * p.x + p.y * 0.33f)
        + 0.25f * std::cos(0.51f * p.y - 0.21f * p.x);
    const float d = std::abs(trailOffset(p)) - trailWidth * 0.5f;
    const float density = glm::mix(glm::smoothstep(-0.1f, 1.25f, d), 1.0f,
                                   glm::smoothstep(52.0f, 88.0f, std::abs(p.y)));
    return glm::u8vec4((131 + warmth * 60) * density, 17 + warmth * 17, 52 + warmth * 9, 9 + 6 * (1 - warmth));
}

std::vector<std::uint8_t> Meadow::bladeMask() const {
    // Thin the dense near mesh with a small tile. GrassCoverage rotates it per cell.
    std::mt19937 bits(seed);
    std::vector<std::uint8_t> mask(maskSize * maskSize);
    for (auto& sample : mask) sample = (bits() % 100 < 54) ? 255 : 127;
    return mask;
}

std::array<EmbeddedTextureData, 3> Meadow::grassTextures() const {
    // Mid-distance cards contain two alpha silhouettes. Build them once, including
    // the blade root-to-tip brightness used by the existing grass shader.
    EmbeddedTextureData blade{{}, 1, 64}, cards{{}, 64, 64}, shine{{}, 1, 64, false, false};
    for (int layer = 0; layer < 2; ++layer) {
        for (int y = 0; y < 64; ++y) {
            const float h = 1.0f - (y + 0.5f) / 64;
            const auto luma = static_cast<std::uint8_t>(53 + 50 * h);
            if (layer == 0) {
                blade.data.insert(blade.data.end(), {luma, luma, luma, 255});
                shine.data.insert(shine.data.end(), {luma, luma, luma, 255});
            }
            for (int x = 0; x < 64; ++x) {
                std::uint8_t alpha = 0;
                for (int i = 0; i < 17; ++i) {
                    float t = h / (0.77f + 0.23f * std::sin(5.4f * i + layer));
                    float center = 6 + i * 3.2f + 7 * t * t * std::sin(i * 3.8f + layer);
                    if (std::abs(center - x) < 2.65f * (1 - t * t)) alpha = 255;
                }
                cards.data.insert(cards.data.end(), {luma, luma, luma, alpha});
            }
        }
    }
    return {std::move(blade), std::move(cards), std::move(shine)};
}

namespace {
constexpr float tau = 6.2831853f;
constexpr vec3 up{0, 1, 0};
vec3 radial(float angle) { return {std::cos(angle), 0, std::sin(angle)}; }

// Fixed conversion keeps the random stream identical across C++ standard libraries.
struct Dice {
    std::mt19937 bits;
    float operator()(float lo = 0, float hi = 1) {
        return std::lerp(lo, hi, static_cast<float>(bits() >> 8) / 16777216.0f);
    }
};

struct Sculpt {
    Dice random;
    MeshData mesh;
    std::vector<MeshIndexRange> leafRanges;
    std::uint32_t solidIndices = 0;

    std::uint32_t point(vec3 p, vec3 n, vec3 pigment, float leaf = 0, vec2 motion = {}) {
        mesh.vertices.push_back({p, glm::normalize(n), motion, glm::vec4(pigment, leaf)});
        return static_cast<std::uint32_t>(mesh.vertices.size() - 1);
    }
    void quad(unsigned a, unsigned b, unsigned c, unsigned d) {
        mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
    }

    void branch(vec3 a, vec3 b, float r, float tip, vec3 pigment, int sides = 8) {
        vec3 axis = glm::normalize(b - a);
        vec3 side = glm::normalize(glm::cross(axis, std::abs(axis.x) > 0.85f ? up : vec3(1, 0, 0)));
        vec3 cross = glm::cross(axis, side);
        for (int i = 0; i <= sides; ++i) {
            float t = tau * i / sides;
            vec3 n = std::cos(t) * side + std::sin(t) * cross;
            vec3 color = pigment * (0.92f + 0.12f * std::sin(t * 3));
            auto j = point(a + r * n, n, color * 0.73f);
            point(b + tip * n, n, color);
            if (i) quad(j - 2, j, j + 1, j - 1);
        }
    }

    // An irregular inner volume holds colour in the gaps. Leaf sprays share its
    // normals, rather than the directions of the individual flat triangles.
    void crown(vec3 center, vec3 size, vec3 tint, int sprays) {
        const auto scale = size.x;
        const float phase = random(0, tau);
        const auto shell = [&](vec3 n) {
            return center + n * size * (0.92f + 0.074f * std::sin(phase + 6 * n.x + 4 * n.z)
                                       + 0.066f * std::cos(n.z * 7 - n.y * 5));
        };
        const auto tone = [&](vec3 n) {
            return tint * glm::mix(vec3(0.42f, 0.60f, 0.80f), vec3(1.38f, 1.14f, 0.84f), n.y * 0.5f + 0.5f);
        };
        for (int j = 0; j <= 6; ++j) {
            float lat = tau * (j / 12.0f - 0.25f);
            for (int i = 0; i <= 12; ++i) {
                vec3 n = radial(tau * i / 12) * std::cos(lat) + up * std::sin(lat);
                auto id = point(shell(n), n, tone(n) * 0.78f, 0.6f, {0.025f * scale, 0});
                if (j && i) quad(id - 14, id - 13, id, id - 1);
            }
        }
        const auto first = static_cast<unsigned>(mesh.indices.size());
        for (int i = 0; i < sprays; ++i) {
            float y = 2 * (i + 0.5f) / sprays - 1;
            vec3 n = radial(i * 2.399963f + phase) * std::sqrt(1 - y * y) + up * y;
            vec3 root = shell(n) + n * random(-0.04f, 0.105f) * scale;
            vec3 tangent = glm::normalize(glm::cross(n, up));
            float tilt = random(0, tau);
            vec3 arm = std::cos(tilt) * tangent + std::sin(tilt) * glm::cross(n, tangent);
            vec3 pigment = tone(n) * random(0.72f, 1.33f);
            const auto length = scale * random(0.065f, 0.135f);
            for (int k = -1; k <= 1; ++k) {
                vec3 dir = glm::normalize(arm + glm::cross(n, arm) * (k * 1.15f) + 0.47f * n);
                vec3 side = glm::cross(n, dir) * length * 0.31f;
                vec3 mid = root + dir * length * 0.42f;
                vec2 wind{scale * 0.026f, 0.009f};
                auto id = point(root, n, pigment * 0.68f, 0.8f, wind);
                point(mid + side, n, pigment, 1, wind);
                point(root + dir * length, n, pigment * 1.24f, 1, wind * 1.6f);
                point(mid - side, n, pigment, 1, wind);
                quad(id, id + 1, id + 2, id + 3);
            }
        }
        leafRanges.push_back({first, static_cast<unsigned>(mesh.indices.size()) - first});
    }

    void tree(vec3 tint, bool slender) {
        const vec3 bark{0.37f, 0.17f, 0.074f};
        vec3 fork = radial(random(0, tau)) * 0.32f + up * 2.45f;
        branch(-up * 0.56f, fork + up * 0.16f, 0.45f, 0.274f, bark, 12);
        branch(fork - up * 0.25f, up * 6.6f, 0.3f, 0.08f, bark);
        solidIndices = static_cast<unsigned>(mesh.indices.size());
        for (int i = 0; i < 7; ++i) {
            vec3 end = radial(i * tau / 7) * random(0.65f, 1.18f) - up * 0.24f;
            branch(up * 0.63f, end, 0.27f, 0.06f, bark);
        }
        const auto phase = random(0, tau);
        for (int i = 0; i < 11; ++i) {
            float t = i * 0.1f;
            vec3 dir = radial(phase + 2.4f * i);
            vec3 center = dir * ((slender ? 1.26f : 2.47f) * (1 - t * t) * random(0.76f, 1.25f))
                + up * (4.25f + (slender ? 4.1f : 2.7f) * t + random(-0.38f, 0.38f));
            vec3 base = glm::mix(fork, up * 5.4f, t);
            vec3 elbow = glm::mix(base, center, 0.52f) - up * 0.34f;
            vec3 axis = glm::normalize(elbow - base);
            branch(base, elbow + axis * 0.07f, 0.148f, 0.09f, bark);
            branch(elbow - axis * 0.07f, center, 0.092f, 0.038f, bark);
            vec3 side = glm::cross(dir, up);
            vec3 sprig = elbow + side * 0.39f + up * 0.43f;
            branch(elbow, sprig, 0.062f, 0.04f, bark, 5);
            branch(sprig, center + side * 0.67f, 0.042f, 0.009f, bark, 5);
            float r = random(1.39f, 1.92f) * (slender ? 0.73f : 1.0f);
            crown(center, vec3(r, r * (slender ? 1.19f : 0.74f), r * 0.95f),
                  tint * (0.72f + 0.42f * t), 275);
        }
    }

    void boulder(float skew) {
        constexpr int sides = 9;
        std::array<vec3, sides> prev{};
        const auto face = [&](vec3 a, vec3 b, vec3 c) {
            vec3 n = glm::normalize(glm::cross(b - a, c - a));
            vec3 pigment = vec3(0.35f, 0.31f, 0.285f) * random(0.81f, 1.23f);
            const auto corner = [&](vec3 p) {
                float moss = glm::smoothstep(0.34f, 0.83f, n.y + 0.32f * std::sin(6*p.x + 3*p.z));
                vec3 color = glm::mix(pigment, vec3(0.24f, 0.42f, 0.055f), moss);
                return point(p, n, color * glm::clamp(0.64f + 0.43f * p.y, 0.4f, 1.0f), -1.0f);
            };
            mesh.indices.push_back(corner(a));
            mesh.indices.push_back(corner(b));
            mesh.indices.push_back(corner(c));
        };
        for (int ring = 0; ring < 4; ++ring) {
            auto next = prev;
            for (int i = 0; i < sides; ++i) {
                const float radius = std::array{0.94f, 1.02f, 0.84f, 0.56f}[ring];
                float h = std::array{-0.48f, 0.2f, 0.83f, 1.05f}[ring];
                vec3 p = radial(tau*i/sides + 0.11f * ring) * radius * random(0.87f, 1.13f);
                next[i] = {p.x + skew * h, h + random(-0.085f, 0.085f), p.z * 0.83f};
            }
            for (int i = 0; i < sides && ring; ++i) {
                int j = (i + 1) % sides;
                face(prev[i], next[i], next[j]);
                face(prev[i], next[j], prev[j]);
                if (ring == 3) face(next[i], {skew, 1.12f, 0}, next[j]);
            }
            prev = next;
        }
        solidIndices = static_cast<unsigned>(mesh.indices.size());
    }

    void flowers(vec3 color) {
        for (int i = 0; i < 12; ++i) {
            vec3 base = radial(i * 2.4f) * std::sqrt(i * 0.045f);
            vec3 axis = radial(i * 3.7f) * random(0.12f, 0.70f);
            vec3 head = base + up * random(0.36f, 0.72f) + axis * 0.21f;
            const float radius = random(0.025f, 0.049f);
            branch(base - up * 0.18f, head, 0.008f, 0.005f, {0.13f, 0.34f, 0.053f}, 3);
            for (int j = 0; j < 6; ++j) {
                vec3 dir = radial(j * tau / 6 + i);
                vec3 mid = head + dir * radius + up * radius * (0.24f - glm::dot(axis,dir));
                vec3 side = glm::cross(up, dir) * radius * 0.58f;
                unsigned id = point(head, up, {1.8f, 0.73f, 0.05f});
                point(mid + side, up, color);
                point(mid + dir * radius * 0.58f + up * radius * 0.34f, up, color);
                point(mid - side, up, color);
                quad(id, id + 1, id + 2, id + 3);
            }
        }
    }

    void butterfly() {
        // Negative motion.x selects flutter around the local Z axis in the vertex shader.
        for (float sign : {-1.0f, 1.0f}) {
            for (float end : {-1.0f, 1.0f}) {
                float w = sign * (end > 0 ? 0.094f : 0.072f);
                vec3 pigment = end > 0 ? vec3(1.74f, 0.55f, 0.038f) : vec3(1.54f, 0.24f, 0.015f);
                auto id = point({}, up, {0.1f, 0.04f, 0.02f}, 0, {-1, 0});
                point({w * 0.87f, 0, 0}, up, pigment, 0, {-1, 0});
                point({w, 0, 0.079f * end}, up, {0.25f, 0.055f, 0.02f}, 0, {-1, 0});
                point({w * 0.54f, 0, 0.066f * end}, up, pigment, 0, {-1, 0});
                quad(id, id + 1, id + 2, id + 3);
            }
        }
    }

    MeshData finish(const char* name) {
        auto& mat = mesh.materials.emplace_back();
        mat.name = name;
        mat.doubleSided = true;
        mat.shaderConfiguration.shader(ShaderStage::Vertex) = "shader_meadow.vert";
        mat.shaderConfiguration.shader(ShaderStage::Fragment) = "shader_meadow.frag";
        auto& part = mesh.parts.emplace_back();
        part.indexCount = static_cast<unsigned>(mesh.indices.size());
        // Retain the connected volumes at every distance; thin out the leaf sprays.
        if (!leafRanges.empty()) {
            for (int level = 0; level < 2; ++level) {
                auto& range = part.lowerLods[level];
                range.firstIndex = static_cast<unsigned>(mesh.indices.size());
                const auto copy = [&](unsigned first, unsigned end) {
                    for (auto i = first; i < end; ++i) {
                        const auto index = mesh.indices[i];
                        mesh.indices.push_back(index);
                    }
                };
                unsigned cursor = 0;
                for (auto leaves : leafRanges) {
                    copy(cursor, leaves.firstIndex);
                    cursor = leaves.firstIndex + leaves.indexCount;
                    if (level == 0) {
                        for (unsigned i = leaves.firstIndex; i < cursor; i += 24) copy(i, i + 6);
                    }
                }
                copy(cursor, part.indexCount);
                range.indexCount = static_cast<unsigned>(mesh.indices.size()) - range.firstIndex;
            }
        }
        auto& bounds = mesh.hierarchy;
        bounds.hasBounds = true;
        for (const auto& v : mesh.vertices) {
            float padding = v.texCoord.x < 0 ? 2.0f : 0.12f;
            bounds.boundsMinimum = glm::min(bounds.boundsMinimum, v.position - padding);
            bounds.boundsMaximum = glm::max(bounds.boundsMaximum, v.position + padding);
        }
        return std::move(mesh);
    }
};
} // namespace

std::vector<Meadow::Model> Meadow::populate(const TerrainScene& terrain) const {
    enum Kind { Oak, Lime, Gold, Birch, Shrub, Stone, Slate, White, Coral, Blue, Butterfly, Count };
    std::vector<Model> models(Count);
    for (int i = 0; i < Count; ++i) {
        Sculpt shape{Dice{std::mt19937(seed + i)}, {}, {}};
        if (i <= Birch) {
            constexpr vec3 colors[] = {{0.23f,0.46f,0.043f}, {0.36f,0.59f,0.055f},
                {1.16f,0.47f,0.028f}, {0.14f,0.45f,0.15f}};
            shape.tree(colors[i], i == Birch);
            models[i].mesh = shape.finish("Meadow / canopy");
        } else if (i == Shrub) {
            for (int j = 0; j < 4; ++j) {
                shape.crown(radial(j * 2.4f) * 0.44f + up * (0.57f - 0.09f * j),
                            {0.78f, 0.66f, 0.68f}, {0.20f, 0.47f, 0.061f}, 145);
            }
            models[i].mesh = shape.finish("Meadow / shrub");
        } else if (i <= Slate) {
            shape.boulder(i == Stone ? 0.24f : -0.31f);
            models[i].mesh = shape.finish("Meadow / mossy rock");
        } else if (i == Butterfly) {
            shape.butterfly();
            models[i].mesh = shape.finish("Meadow / butterflies");
        } else {
            constexpr vec3 petals[] = {{1.48f,1.42f,1.1f}, {1.55f,0.19f,0.14f}, {0.29f,0.32f,1.54f}};
            shape.flowers(petals[i - White]);
            models[i].mesh = shape.finish("Meadow / flowers");
        }
        models[i].solidIndices = shape.solidIndices;
    }

    Dice dice{std::mt19937(seed)};
    auto place = [&](int kind, vec2 p, float size) {
        auto y = terrain.renderedHeightAtWorld(p);
        if (!y) return;
        auto m = glm::translate(glm::mat4(1), vec3(p.x, *y, p.y));
        m = glm::rotate(m, dice(0, tau), up);
        vec3 stretch(1);
        if (kind == Stone || kind == Slate) stretch = {1.13f, 0.77f, 0.9f};
        models[kind].instances.push_back(glm::scale(m, stretch * size));
    };
    // Frame the bend in the path with a golden tree and a taller green canopy.
    place(Oak, {-8.6f, -11}, 1.19f);
    place(Gold, {9.9f, -17.7f}, 1.08f);
    place(Lime, {-13, -21}, 1.12f);
    place(Birch, {14, -12}, 1.29f);
    place(Birch, {10, -26}, 0.86f);
    place(Oak, {-18, 5}, 1.18f);
    place(Gold, {12, 14}, 1.15f);
    place(Lime, {-1, 23}, 1.20f);
    place(Stone, {-3.7f, -6.2f}, 1.16f);
    place(Slate, {-2.6f, -5.8f}, 0.59f);
    place(Shrub, {-4.7f, -6.9f}, 1.1f);
    place(Slate, {6.8f, -8.9f}, 1.49f);
    place(Stone, {5.5f, -8.5f}, 0.73f);
    place(Shrub, {6.5f, -9.8f}, 1.42f);

    for (int i = 0; i < groves; ++i) {
        const vec3 d = radial(i * 2.4f + dice(-0.32f, 0.32f));
        vec2 center = vec2(d.x,d.z) * dice(31, 129);
        for (int j = 0; j < 7; ++j) {
            vec2 p = center + vec2{dice(-11, 11), dice(-11, 11)};
            if (std::abs(trailOffset(p)) < 7 || glm::length(p) < 26) continue;
            if (height(p) > 28 || std::abs(height(p + vec2(1,0)) - height(p - vec2(1,0))) > 1.15f ||
                std::abs(height(p + vec2(0,1)) - height(p - vec2(0,1))) > 1.15f) continue;
            float v = dice();
            place(v < 0.06f ? Gold : v < 0.37f ? Birch : v < 0.60f ? Lime : Oak, p, dice(0.63f,1.5f));
        }
    }
    for (int i = 0; i < 78; ++i) {
        vec2 p{dice(-51, 51), dice(-51, 51)};
        if (std::abs(trailOffset(p)) < 4.4f) continue;
        float r = dice(0.49f, 2.64f);
        if (std::abs(p.x) < 3.2f && p.y < 0 && p.y > -20) p.x -= 9;
        place(i % 2 ? Stone : Slate, p, r);
        place(Shrub, p + vec2(r * 0.91f, r * 0.54f), dice(0.64f, 1.65f));
        place(Stone, p - vec2(r, 0), r * 0.49f);
    }
    for (int i = 0; i < 155; ++i) {
        float z = dice(-35, 31);
        float x = -trailOffset({0,z}) + (i % 2 ? 1 : -1) * (trailWidth * 0.5f + dice(0.75f, 7.5f));
        place(i % 5 < 3 ? White : i % 5 == 3 ? Coral : Blue, {x,z}, dice(0.78f, 1.28f));
    }
    for (int i = 0; i < 65; ++i) {
        float z = dice(-22, 19);
        place(Slate, {-trailOffset({0,z}) + dice(-1.12f, 1.12f), z}, dice(0.022f, 0.078f));
    }
    for (int i = 0; i < 24; ++i) {
        float z = dice(-20, 13);
        const float x = -trailOffset({0,z}) + dice(-5, 5);
        place(Butterfly, {x, z}, dice(0.84f, 1.18f));
    }
    return models;
}

void Meadow::appendColliders(TerrainMeshData& geometry, std::span<const Model> models) {
    // One additional static BVH for the solid parts only. Omit tiny pebbles so
    // walking along the path never bumps the camera.
    TerrainChunkMesh solids;
    solids.indexOffset = geometry.indices.size();
    solids.boundsMinimum = vec3(std::numeric_limits<float>::max());
    solids.boundsMaximum = -solids.boundsMinimum;
    for (const auto& model : models) {
        if (!model.solidIndices) continue;
        const auto& mesh = model.mesh;
        const auto end = mesh.indices.begin() + model.solidIndices;
        const auto lastVertex = *std::max_element(mesh.indices.begin(), end);
        for (const auto& m : model.instances) {
            if (glm::length(vec3(m[1])) < 0.16f) continue;
            const auto offset = static_cast<unsigned>(geometry.vertices.size());
            for (unsigned i = 0; i <= lastVertex; ++i) {
                auto& v = geometry.vertices.emplace_back();
                v.position = vec3(m * glm::vec4(mesh.vertices[i].position, 1));
                solids.boundsMinimum = glm::min(solids.boundsMinimum, v.position);
                solids.boundsMaximum = glm::max(solids.boundsMaximum, v.position);
            }
            for (auto it = mesh.indices.begin(); it != end; ++it) geometry.indices.push_back(offset + *it);
        }
    }
    solids.indexCount = geometry.indices.size() - solids.indexOffset;
    if (solids.indexCount) geometry.chunks.push_back(solids);
}
} // namespace VulkCore
