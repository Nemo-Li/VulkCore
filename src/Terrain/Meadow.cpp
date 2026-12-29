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
    // Retain a walkable saddle. Each successive crest has a different bearing
    // and profile, so the near slopes overlap the distant ones as the eye moves.
    const float rolls = 0.45f + 0.21f * std::sin(p.x * 0.105f + p.y * 0.072f)
        + 0.10f * std::cos(p.y * 0.15f - p.x * 0.037f) + 0.045f * std::sin(p.x * 0.29f);
    const float hills = hillHeight * glm::smoothstep(4.0f, 39.0f, r) * (0.21f + 0.68f * valley) * rolls;
    const float floor = 10 + 0.24f * std::sin(p.x * 0.33f) * std::sin(p.y * 0.27f);
    if (r < 23.0f) return floor + hills;

    const float a = std::atan2(p.x, -p.y);
    const auto crest = [](float offset, float width) {
        return 1.0f - glm::smoothstep(0.0f, width, std::abs(offset));
    };
    const float shoulder = crest(r - 57 - 9 * std::sin(4*a), 25) *
        (0.31f + 0.14f * std::sin(9*a - 1) + 0.086f * std::sin(15*a));
    const float ridge = crest(r - 92 + 12 * std::sin(5*a), 38) *
        (8 + 3 * std::sin(7*a - 1.9f) + 2 * std::cos(14*a + 0.8f));
    const float horizon = glm::smoothstep(122.0f, 179.0f, r) *
        (24 + 6 * std::sin(6*a - 1) + 3 * std::cos(18*a) + 1.2f * std::cos(32*a)
              + 0.53f * std::sin(78*a) + 0.33f * std::sin(165*a));
    // A group of overlapping sandstone shelves. Quantised ledge heights
    // and a warped lip give the skyline broken, flat-topped silhouettes.
    const float lip = r + 5 * std::sin(24*a) + 1.7f * std::sin(53*a) + 0.62f * std::sin(167*a);
    const float shelf = 0.47f + 0.31f * std::cos(5*a - 1.17f) + 0.19f * std::sin(13*a - 1.39f);
    const float lower = glm::smoothstep(108.0f, 114.0f, lip) * glm::smoothstep(0.50f, 0.53f, shelf);
    const float flank = lip + 3 * std::sin(37*a) + 0.62f * std::sin(79*a + r * 0.76f);
    const float upper = 0.58f * glm::smoothstep(114.0f, 118.0f, flank)
        + 0.42f * glm::smoothstep(118.0f, 121.0f, flank + 1.6f * std::sin(59*a));
    const float steps = 14 * glm::smoothstep(0.58f, 0.598f, shelf)
        + 8 * glm::smoothstep(0.72f, 0.75f, shelf) + 5 * glm::smoothstep(0.84f, 0.86f, shelf);
    const float crag = (lower * 9 + upper * (steps + 1.3f * std::sin(34*a) + 0.6f * std::sin(93*a)))
        * (1 - glm::smoothstep(140.0f, 160.0f, r));
    return floor + hillHeight * shoulder + hills * (1 - glm::smoothstep(57.0f, 103.0f, r))
        + ridge + std::max(crag, horizon);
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

// Keep air between the blades. Red stores premultiplied pigment so filtered
// edges retain their colour. The centre is opaque for branches in the shadow pass.
EmbeddedTextureData leafSpray() {
    constexpr int size = 256, count = 72;
    EmbeddedTextureData image{{}, size, size, false, false};
    image.data.resize(size * size * 4);
    Dice rng{std::mt19937{4281}};
    for (int i = 0; i < count; ++i) {
        const float a = i * 2.399963f;
        const vec2 radialDir{std::cos(a), std::sin(a)};
        const float reach = 0.356f + 0.036f * std::sin(3*a) + 0.022f * std::cos(5*a);
        const vec2 center = radialDir * (reach * std::pow(float(i) / count, 0.62f));
        const float turn = a + rng(-1.45f, 1.45f);
        const vec2 axis{std::cos(turn), std::sin(turn)};
        const float halfLength = rng(0.042f, 0.082f);
        const float halfWidth = halfLength * rng(0.45f, 0.63f);
        const float curl = rng(-0.27f, 0.27f);
        const float tint = rng(0.51f, 0.83f);
        const auto lo = glm::max(glm::ivec2(0), glm::ivec2((center + 0.5f - halfLength) * float(size)));
        const auto hi = glm::min(glm::ivec2(size - 1), glm::ivec2((center + 0.5f + halfLength) * float(size)));
        for (int y = lo.y; y <= hi.y; ++y) {
            for (int x = lo.x; x <= hi.x; ++x) {
                const vec2 d = (vec2(x, y) + 0.5f) / float(size) - 0.5f - center;
                const float u = glm::dot(d, axis) / halfLength;
                const float v = glm::dot(d, vec2(-axis.y, axis.x)) / halfWidth - curl * u*u;
                const float outline = (1 - u*u) * (1 - 0.23f*u);
                if (std::abs(v) > outline) continue;
                const float fold = v > 0 ? 0.034f : -0.034f;
                const float vein = 0.07f * (1 - glm::smoothstep(0.0f, 0.13f, std::abs(v)));
                auto* pixel = &image.data[(y * size + x) * 4];
                pixel[0] = static_cast<std::uint8_t>(255 * (tint + 0.06f * u + fold + vein));
                pixel[3] = 255;
            }
        }
    }
    return image;
}

struct Sculpt {
    Dice random;
    MeshData mesh;
    struct Lobe {
        vec3 center;
        float radius;
        MeshIndexRange sprays;
    };
    std::vector<Lobe> lobes;
    std::uint32_t solidIndices = 0;
    MeshPart part{};

    // The meadow fragment shader reads the surface type from the alpha channel.
    std::uint32_t point(vec3 p, vec3 n, vec3 pigment, float type = 0, vec2 motion = {}) {
        mesh.vertices.push_back({p, glm::normalize(n), motion, glm::vec4(pigment, type)});
        mesh.vertices.back().terrainMapping = glm::vec4(0.5f, 0.5f, 0, 0);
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
            auto j = point(a + r * n, n, color * (0.73f + 0.27f * glm::smoothstep(0.0f, 3.4f, a.y)));
            point(b + tip * n, n, color * (0.73f + 0.27f * glm::smoothstep(0.0f, 3.4f, b.y)));
            if (i) quad(j - 2, j, j + 1, j - 1);
        }
    }

    // Recess the solid core behind the leaves. Each spray carries a single
    // centre and shading normal, independent of its orientation on screen.
    void crown(vec3 center, vec3 size, vec3 tint, int sprays, float canopyWeight = 0.21f) {
        const float scale = size.x;
        const float phase = random(0, tau);
        const auto shell = [&](vec3 n) {
            const float bulge = 0.91f + 0.084f * std::sin(phase + 6*n.x + 4*n.z)
                + 0.055f * std::cos(n.z*7 - n.y*5) + 0.035f * std::sin(11*n.x - 5*n.y);
            return center + n * size * bulge;
        };
        const auto facing = [&](vec3 n) {
            const vec3 offset = center - up * (center.y > 2 ? 5.35f : 0.35f);
            return glm::normalize(n / size * scale + offset * canopyWeight);
        };
        const vec2 wind{0.026f * scale, 0.006f};
        // Repeat the fine leaf pattern on the opaque underlayer. Use an
        // integral number of repeats around the equator to close the seam.
        const float repeats = std::round(6.0f + 7.0f * scale);
        for (int j = 0; j <= 7; ++j) {
            const float lat = tau * (j / 14.0f - 0.25f);
            for (int i = 0; i <= 14; ++i) {
                vec3 n = radial(tau * i / 14) * std::cos(lat) + up * std::sin(lat);
                auto id = point(glm::mix(center, shell(n), 0.94f), facing(n), tint * 0.87f, 0.6f, wind);
                mesh.vertices[id].terrainMapping.z = i * repeats / 14;
                mesh.vertices[id].terrainMapping.w = j * repeats / 14;
                if (j && i) quad(id - 16, id - 15, id, id - 1);
            }
        }
        const auto first = static_cast<unsigned>(mesh.indices.size());
        for (int i = 0; i < sprays; ++i) {
            const float y = 2 * (i + 0.5f) / sprays - 1;
            const vec3 n = radial(i * 2.399963f + phase) * std::sqrt(1 - y*y) + up * y;
            const float tilt = random(0, tau);
            const vec2 axis{std::cos(tilt), std::sin(tilt)};
            const vec3 root = shell(n) + n * random(-0.044f, 0.105f) * scale;
            const float radius = (0.40f + 0.75f * scale) * random(0.134f, 0.196f);
            const vec2 sway = wind + vec2(0, random(0.004f, 0.016f));
            const vec3 paint = tint * random(0.94f, 1.06f);
            for (vec2 uv : {vec2(0,0), vec2(1,0), vec2(1,1), vec2(0,1)}) {
                const vec2 corner = axis * (2*uv.x - 1) + vec2(-axis.y, axis.x) * (2*uv.y - 1);
                point(root, facing(n), paint, 1, sway);
                mesh.vertices.back().terrainMapping = glm::vec4(uv, corner * radius);
            }
            const auto id = static_cast<unsigned>(mesh.vertices.size()) - 4;
            quad(id, id + 1, id + 2, id + 3);
        }
        lobes.push_back({center, scale, {first, static_cast<unsigned>(mesh.indices.size()) - first}});
    }

    // Bake soft occlusion between neighbouring lobes once per prototype.
    // The outward-facing half of an isolated lobe is unaffected.
    void shadeFoliage() {
        for (std::size_t i = 0; i < mesh.vertices.size();) {
            const auto& v = mesh.vertices[i];
            if (v.color.a <= 0) {
                ++i;
                continue;
            }
            float occlusion = 0;
            for (const auto& lobe : lobes) {
                const vec3 d = lobe.center - v.position;
                const float facing = glm::dot(d, v.normal);
                if (facing <= 0) continue;
                const float r2 = lobe.radius * lobe.radius;
                const float dist2 = glm::dot(d,d);
                occlusion += facing * r2 / (std::sqrt(dist2) * (dist2 + r2));
            }
            const float open = 0.40f + 0.60f * std::exp(-1.5f * occlusion);
            const glm::vec4 pigment(vec3(v.color) * open, v.color.a);
            // One occlusion sample suffices for the four corners of a spray.
            const unsigned count = v.color.a > 0.8f ? 4 : 1;
            for (unsigned j = 0; j < count; ++j) mesh.vertices[i++].color = pigment;
        }
    }

    void tree(vec3 tint, bool slender) {
        const vec3 bark{0.31f, 0.175f, 0.102f};
        vec3 fork = radial(random(0, tau)) * 0.32f + up * 2.45f;
        branch(-up * 0.56f, fork + up * 0.03f, 0.45f, 0.286f, bark, 12);
        branch(fork - up * 0.09f, up * 6.6f, 0.277f, 0.08f, bark);
        solidIndices = static_cast<unsigned>(mesh.indices.size());
        for (int i = 0; i < 7; ++i) {
            vec3 end = radial(i * tau / 7) * random(0.65f, 1.18f) - up * 0.24f;
            branch(up * 0.63f, end, 0.27f, 0.06f, bark);
        }
        const auto phase = random(0, tau);
        std::array<vec3, 5> lowerTwigs;
        for (int i = 0; i < 11; ++i) {
            float t = i * 0.1f;
            vec3 dir = radial(phase + 2.4f * i);
            vec3 center = dir * ((slender ? 1.32f : 2.53f) * (1 - t * t) * random(0.87f, 1.37f))
                + up * (4.03f + (slender ? 4.20f : 2.69f) * t + random(-0.52f, 0.52f));
            vec3 base = glm::mix(fork, up * 6.6f, t * 0.72f);
            vec3 elbow = glm::mix(base, center, 0.46f) + up * 0.13f;
            vec3 axis = glm::normalize(elbow - base);
            branch(base, elbow + axis * 0.02f, 0.122f, 0.082f, bark);
            branch(elbow - axis * 0.015f, center, 0.081f, 0.038f, bark);
            vec3 side = glm::cross(dir, up);
            vec3 sprig = elbow + side * 0.39f + up * 0.43f;
            branch(elbow, sprig, 0.062f, 0.04f, bark, 5);
            branch(sprig, center + side * 0.67f, 0.042f, 0.009f, bark, 5);
            float r = random(1.37f, 1.93f) * (slender ? 0.73f : 1.0f);
            if (i < 5) {
                lowerTwigs[i] = center + (dir * 0.40f + side * (i % 2 ? 0.58f : -0.58f) - up * 0.57f) * r;
                branch(sprig, lowerTwigs[i], 0.044f, 0.009f, bark, 5);
            }
            crown(center, vec3(r, r * (slender ? 1.14f : 0.84f), r * 0.95f),
                  tint * (0.81f + 0.32f * t), 588);
        }
        for (auto tip : lowerTwigs) {
            const float size = random(0.57f, 0.93f) * (slender ? 0.8f : 1.0f);
            // Let the lower twigs inherit more of the canopy's light direction.
            crown(tip, vec3(1.1f, 0.85f, 1.0f) * size, tint * 0.83f, 164, 0.49f);
        }
    }

    // Intersect rays from the centre with a softly bevelled set of cut planes.
    // The same displaced surface is used for drawing and for static collision.
    void boulder(float skew) {
        const float phase = random(0, tau);
        std::array<vec3, 12> cuts;
        for (int i = 0; i < 6; ++i) {
            const float a = phase + (i + random(-0.18f, 0.18f)) * tau / 6;
            cuts[i] = (radial(a) + up * random(-0.15f, 0.22f)) * random(0.91f, 1.12f);
            cuts[i + 6] = radial(a + 0.18f) * random(0.54f, 0.77f) + up * random(0.58f, 0.81f);
        }
        const auto surface = [&](vec3 q) {
            float support = std::max(-q.y, q.y + 0.085f*q.x - 0.09f*q.z);
            for (const auto& cut : cuts) {
                const float d = glm::dot(q, cut);
                const float bevel = std::max(0.0f, 0.115f - std::abs(support - d));
                support = std::max(support, d) + bevel * bevel / 0.46f;
            }
            const vec3 p = q / support;
            const float strata = p.y + p.x * 0.14f - p.z * 0.09f;
            const float ledge = 0.046f * std::sin(12*strata + phase) + 0.018f * std::sin(25*strata);
            const float chip = 0.021f * std::sin(9*p.z + 5*p.y) * std::sin(13*p.x + 6*p.y);
            return (p + q * (ledge + chip)) * vec3(1.06f, 0.81f, 0.86f)
                + vec3(skew*p.y, 0.16f, 0);
        };
        constexpr unsigned steps = 16;
        for (vec3 face : {up, -up, vec3(1,0,0), vec3(-1,0,0), vec3(0,0,1), vec3(0,0,-1)}) {
            const vec3 u = face.y == 0 ? up : vec3(1,0,0);
            const vec3 v = glm::cross(face, u);
            for (unsigned y = 0; y <= steps; ++y) {
                for (unsigned x = 0; x <= steps; ++x) {
                    const vec3 q = glm::normalize(face + u * (2.0f*x/steps - 1) + v * (2.0f*y/steps - 1));
                    const auto tangent = [&](vec3 axis) {
                        return surface(glm::normalize(q + axis * 0.049f)) -
                               surface(glm::normalize(q - axis * 0.049f));
                    };
                    const vec3 p = surface(q);
                    const vec3 n = glm::normalize(glm::cross(tangent(u), tangent(v)));
                    const float base = glm::smoothstep(-0.17f, 0.55f, p.y);
                    point(p, n, glm::mix(vec3(0.18f,0.16f,0.14f),
                        vec3(0.46f,0.385f,0.29f), base), -1);
                }
            }
        }
        // Coarse grids reuse the same sampled surface, including the seams.
        const auto grid = [&](unsigned stride) {
            const auto first = static_cast<unsigned>(mesh.indices.size());
            constexpr unsigned row = steps + 1;
            for (unsigned face = 0; face < 6; ++face) {
                for (unsigned y = 0; y < steps; y += stride) {
                    for (unsigned x = 0; x < steps; x += stride) {
                        const auto id = (face * row + y) * row + x;
                        quad(id, id + stride, id + stride * (row + 1), id + stride * row);
                    }
                }
            }
            return MeshIndexRange{first, static_cast<unsigned>(mesh.indices.size()) - first};
        };
        part.indexCount = solidIndices = grid(1).indexCount;
        part.lowerLods[0] = grid(2);
        part.lowerLods[1] = grid(4);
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
        if (!part.indexCount) part.indexCount = static_cast<unsigned>(mesh.indices.size());
        // Retain the connected volumes at every distance; thin out the leaf sprays.
        if (!lobes.empty()) {
            shadeFoliage();
            static const auto spray = leafSpray();
            mat.embeddedTexture = spray;
            mat.alphaCutoff = 0.38f;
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
                for (const auto& lobe : lobes) {
                    const auto& leaves = lobe.sprays;
                    copy(cursor, leaves.firstIndex);
                    cursor = leaves.firstIndex + leaves.indexCount;
                    const auto stride = level == 0 ? 3u : 12u;
                    for (unsigned i = leaves.firstIndex; i < cursor; i += 6 * stride) copy(i, i + 6);
                }
                copy(cursor, part.indexCount);
                range.indexCount = static_cast<unsigned>(mesh.indices.size()) - range.firstIndex;
            }
        }
        mesh.parts.push_back(part);
        auto& bounds = mesh.hierarchy;
        bounds.hasBounds = true;
        for (const auto& v : mesh.vertices) {
            float padding = v.texCoord.x < 0 ? 2.0f : 0.12f;
            // Allow for all possible camera and light directions.
            if (v.color.a > 0.8f) padding += glm::length(vec2(v.terrainMapping.z, v.terrainMapping.w));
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
            constexpr vec3 colors[] = {{0.195f,0.385f,0.071f}, {0.29f,0.51f,0.093f},
                {0.87f,0.525f,0.073f}, {0.092f,0.31f,0.104f}};
            shape.tree(colors[i], i == Birch);
            models[i].mesh = shape.finish("Meadow / canopy");
        } else if (i == Shrub) {
            for (int j = 0; j < 4; ++j) {
                shape.crown(radial(j * 2.4f) * 0.44f + up * (0.57f - 0.09f * j),
                            {0.78f, 0.66f, 0.68f}, {0.19f, 0.39f, 0.039f}, 440);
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
        if (kind == Stone || kind == Slate) stretch = {1.07f, kind == Stone ? 1.07f : 0.91f, 0.93f};
        models[kind].instances.push_back(glm::scale(m, stretch * size));
    };
    const auto levelGround = [&](vec2 p, float maxRise) {
        return std::abs(height(p + vec2(1,0)) - height(p - vec2(1,0))) <= maxRise &&
               std::abs(height(p + vec2(0,1)) - height(p - vec2(0,1))) <= maxRise;
    };
    // Frame the bend in the path with a golden tree and a taller green canopy.
    place(Oak, {-8.6f, -11}, 0.94f);
    place(Gold, {10.8f, -19.5f}, 0.96f);
    place(Lime, {-16, -21}, 0.82f);
    place(Birch, {17, -12}, 1.17f);
    place(Birch, {16, -26}, 0.79f);
    place(Oak, {-18, 5}, 1.18f);
    place(Gold, {12, 14}, 1.15f);
    place(Lime, {-1, 23}, 1.20f);
    place(Stone, {-3.7f, -6.2f}, 1.35f);
    place(Slate, {-2.6f, -5.8f}, 0.59f);
    place(Shrub, {-4.7f, -6.9f}, 1.1f);
    place(Slate, {6.16f, -9.7f}, 1.47f);
    place(Stone, {5.02f, -8.8f}, 0.61f);
    place(Shrub, {7.4f, -10.1f}, 1.68f);

    // Give the trail an open sightline to the distant escarpment.
    for (int i = 0; i < groves; ++i) {
        const vec3 d = radial(i * 2.4f + dice(-0.32f, 0.32f));
        vec2 center = vec2(d.x,d.z) * dice(31, 129);
        for (int j = 0; j < 7; ++j) {
            vec2 p = center + vec2{dice(-11, 11), dice(-11, 11)};
            if (std::abs(trailOffset(p)) < 7 || glm::length(p) < 26) continue;
            if (p.y < 0 && std::abs(p.x) < -p.y * 0.43f) continue;
            if (height(p) > 24 || !levelGround(p, 1.15f)) continue;
            float v = dice();
            place(v < 0.06f ? Gold : v < 0.37f ? Birch : v < 0.60f ? Lime : Oak, p, dice(0.63f,1.5f));
        }
    }
    place(Lime, {-12.8f, -32.5f}, 0.91f);
    place(Birch, {-15.8f, -34}, 0.82f);
    place(Gold, {-7.5f, -47}, 0.69f);
    place(Oak, {23, -40}, 1.09f);
    dice.bits.seed(seed + 12);
    for (int i = 0; i < 78; ++i) {
        vec2 p{dice(-51, 51), dice(-51, 51)};
        if (std::abs(trailOffset(p)) < 4.4f) continue;
        float r = dice(0.52f, 2.23f);
        if (std::abs(p.x) < 3.2f && p.y < 0 && p.y > -20) p.x -= 9;
        if (!levelGround(p, 0.95f)) continue;
        place(i % 2 ? Stone : Slate, p, r);
        place(Shrub, p + vec2(r * 0.91f, r * 0.54f), dice(0.64f, 1.65f));
        place(Stone, p - vec2(r, 0), r * 0.49f);
    }
    // Search outwards from the valley for a level shelf. A tree rooted deep
    // on the plateau would be hidden by the lip when viewed from below.
    dice.bits.seed(seed + 17);
    for (int i = 0; i < 140; ++i) {
        const float a = (i + dice(-0.42f, 0.42f)) * tau / 140;
        const vec2 direction{std::sin(a), -std::cos(a)};
        for (float r = 110; r <= 132; r += 1) {
            const vec2 p = direction * r;
            if (height(p) < 29 || !levelGround(p, 0.9f)) continue;
            const auto species = dice() < 0.27f ? Birch : Oak;
            place(species, p, dice(0.22f, 0.46f));
            const vec2 offset = vec2(-direction.y, direction.x) * dice(1.3f, 2.5f);
            if (levelGround(p + offset, 0.95f)) place(Lime, p + offset, dice(0.18f, 0.36f));
            break;
        }
    }
    dice.bits.seed(seed + 26);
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
