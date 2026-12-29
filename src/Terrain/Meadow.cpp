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
    const float bends = 2.55f * std::sin(z * 0.146f) - 1.18f * std::sin(z * 0.312f)
        + 3.5f * std::sin(z * 0.078f) * glm::smoothstep(19.0f, 46.0f, std::abs(z));
    return p.x - glm::mix(0.24f * std::sin(z * 0.42f), bends, glm::smoothstep(5.0f, 17.0f, std::abs(z)));
}

float Meadow::trailEdge(vec2 p) const {
    // The approach widens into a meeting of paths. Sample the same boundary for
    // the terrain mesh, grass map and scenery; the shader adds sub-grid wear.
    const float approach = 1 - glm::smoothstep(5.0f, 15.0f, std::abs(p.y - 6.0f));
    const float halfWidth = trailWidth * (0.50f + 0.40f * approach + 0.055f * std::sin(0.47f * p.y));
    float edge = std::abs(trailOffset(p)) - halfWidth;
    const float clearing = glm::length(vec2(0.60f * p.x, p.y + 2.05f - 0.09f * p.x)) - 3.55f;
    const float crossPath = std::abs(p.y + 1.6f + 2.6f * std::sin(0.22f * p.x))
        - trailWidth * 0.46f + std::max(0.0f, std::abs(p.x + 3) - 16);
    edge = std::min({edge, clearing, crossPath});
    return edge + 0.22f * std::sin(p.y * 1.08f + 0.73f * p.x) + 0.17f * std::sin(p.x * 1.7f - p.y * 0.47f);
}

namespace {
// A bluff is an outcrop in the heightfield, so the top, its tree roots and
// the wall share the rendered grid and collision surface. Shear turns the
// bedding planes independently on adjacent blocks.
struct Bluff {
    vec2 center, halfSize;
    float top, shear;
};

constexpr Bluff bluffs[] = {
    // North: a detached pillar, the two faces flanking the waterfall, and
    // lower shoulders coming forward to meet the foothills.
    {{  19,-123}, {3.6f, 6}, 38,  0.12f},
    {{  35,-136}, { 9, 11}, 46,  0.13f},
    {{  43,-133}, { 7, 10}, 43, -0.32f},
    {{  50,-130}, { 7,  9}, 40, -0.18f},
    {{  56,-123}, { 8,  7}, 34,  0.35f},
    {{  28,-117}, { 5,  4}, 22, -0.20f},
    // Across the saddle and under the western clouds.
    {{ -12,-170}, { 9,  7}, 25, -0.07f},
    {{ -24,-161}, { 7,  9}, 23,  0.28f},
    {{-121,-127}, {15, 11}, 47,  0.27f},
    {{-103,-132}, {11,  9}, 41,  0.38f},
    {{ -91,-126}, { 7,  5}, 33, -0.26f},
    {{-133,-114}, { 8,  8}, 35,  0.10f},
    // Break the skyline around the other sides of the valley, leaving
    // passes between groups instead of an unbroken circular wall.
    {{-137, -21}, { 8, 13}, 42, -0.18f},
    {{-130,  -8}, { 7,  8}, 34,  0.29f},
    {{-125,  63}, {13, 17}, 40,  0.21f},
    {{-114,  81}, { 8, 11}, 36, -0.16f},
    {{ -55, 143}, { 9, 12}, 34,  0.09f},
    {{ -38, 149}, {12,  9}, 44, -0.26f},
    {{  29, 129}, {13, 10}, 39,  0.28f},
    {{  38, 117}, { 6,  8}, 33, -0.12f},
    {{ 129,  48}, {11, 17}, 43, -0.39f},
    {{ 138,  30}, { 8, 12}, 38, -0.04f},
    {{ 137,   7}, { 6,  6}, 31,  0.19f},
    {{ 127, -49}, {10, 13}, 36, -0.27f},
    {{ 135, -64}, {14, 12}, 43,  0.13f},
    {{ 114,-119}, {13, 11}, 35,  0.30f},
};

float outcropHeight(vec2 p, float ground) {
    float h = ground;
    for (const auto& block : bluffs) {
        const vec2 d = p - block.center;
        if (std::abs(d.x) > 22 || std::abs(d.y) > 22) continue;
        const vec2 side = glm::abs(d + vec2(d.y, -d.x) * block.shear) - block.halfSize;
        // Bevel the corners and chip the front into broad flutes. Keep the
        // actual wall several samples thick, even on a diagonal grid edge.
        const float bevel = 0.54f * std::min(block.halfSize.x, block.halfSize.y);
        float rim = std::max({side.x, side.y, (side.x + side.y + bevel) * 0.7071f});
        if (rim > 3) continue;
        rim += 0.62f * std::sin(p.x * 0.53f + p.y * 0.39f)
             + 0.37f * std::sin(p.x * 0.87f - p.y * 0.76f);
        const float cap = block.top - 0.09f * rim
            + 0.57f * std::sin(p.x * 0.45f + p.y * 0.21f) + 0.18f * std::sin(p.y + p.x);
        h = std::max(h, glm::mix(cap, ground, glm::smoothstep(-1.75f, 1.95f, rim)));
    }
    return h;
}
} // namespace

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
    const float shoulder = crest(r - 58 - 10 * std::sin(4*a), 25) *
        (0.25f + 0.12f * std::sin(9*a - 1) + 0.086f * std::sin(15*a)) * (0.25f + 0.75f * valley);
    // A low spur running across the valley overlaps the next ridge. Keeping
    // the two summits apart avoids a single steep, grassless cone.
    const float spur = crest(p.y + 55 - 0.24f * p.x, 21) * crest(p.x - 14 + 0.19f * (p.y + 55), 15);
    const float foothills = floor + hillHeight * (shoulder + 0.41f * spur)
        + hills * (1 - glm::smoothstep(43.0f, 89.0f, r));
    if (r < 48) return foothills;

    // Each range dips at a slightly different point along the trail. A low
    // saddle keeps the blue rear range visible between the nearer green hills.
    const float gap = glm::smoothstep(0.03f, 0.31f, std::abs(a + 0.035f));
    const float ridge = crest(r - 96 + 6 * std::sin(5*a) + 1.7f * std::sin(14*a), 30) *
        (6 + 1.9f * std::sin(6*a - 1.9f) + 1.1f * std::cos(10*a + 0.8f) + 0.30f * std::sin(27*a));
    const float divide = crest(r - 136 - 9 * std::sin(8*a) + 4 * std::cos(15*a), 39) *
        (13 + 5 * std::sin(4*a + 0.8f) + 3 * std::sin(11*a) + 0.91f * std::cos(43*a));
    const float horizon = glm::smoothstep(139.0f, 184.0f, r) *
        (25 + 6 * std::sin(6*a - 1) + 3 * std::cos(18*a) + 1.2f * std::cos(32*a)
              + 0.53f * std::sin(78*a) + 0.33f * std::sin(165*a));
    const float ground = foothills + ridge * (0.38f + 0.62f * gap)
        + std::max(divide, horizon) * (0.24f + 0.76f * gap);
    return r > 100 && r < 202 ? outcropHeight(p, ground) : ground;
}

glm::u8vec4 Meadow::grass(vec2 p) const {
    const float warmth = 0.5f + 0.25f * std::sin(0.28f * p.x + p.y * 0.33f)
        + 0.25f * std::cos(0.51f * p.y - 0.21f * p.x);
    const float d = trailEdge(p);
    const float density = glm::mix(glm::smoothstep(-0.12f, 1.15f, d), 1.0f,
                                   glm::smoothstep(52.0f, 88.0f, std::abs(p.y)));
    const float patch = 0.5f + 0.25f * std::sin(p.x * 0.7f + p.y * 0.43f)
        + 0.25f * std::cos(0.18f * p.y - 0.34f * p.x);
    return glm::u8vec4((82 + patch * 78 + warmth * 18) * density, 26 + warmth * 11, 57, 14 + 5 * (1 - warmth));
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

// Keep existing prototype IDs stable: each one also selects a random stream.
enum Kind { Oak, Lime, Gold, Birch, Shrub, Stone, Slate, White, Coral, Blue, Butterfly, Swept, Pine, Swallow, Count };

// Fixed conversion keeps the random stream identical across C++ standard libraries.
struct Dice {
    std::mt19937 bits;
    float operator()(float lo = 0, float hi = 1) {
        return std::lerp(lo, hi, static_cast<float>(bits() >> 8) / 16777216.0f);
    }
};

// A spray is a cluster of folded leaves on small twigs. Use a grid with an
// odd side count so (0.5, 0.5) lies on a leaf for the opaque branch caster.
constexpr int sprayGrid = 3;
EmbeddedTextureData leafSpray() {
    constexpr int cell = 160, size = cell * sprayGrid;
    EmbeddedTextureData image{{}, size, size, false, false};
    image.data.resize(size * size * 4);
    Dice rng{std::mt19937{4281}};
    const auto direction = [](float a) { return vec2(std::cos(a), std::sin(a)); };
    for (int tile = 0; tile < sprayGrid * sprayGrid; ++tile) {
        const glm::ivec2 origin = glm::ivec2(tile % sprayGrid, tile / sprayGrid) * cell;
        const bool needles = tile >= sprayGrid * (sprayGrid - 1);
        // Store luminance and warmth premultiplied for the filtered cutout edges.
        const auto leaf = [&](vec2 center, float turn, float length, float tone) {
            const vec2 axis = direction(turn);
            const float halfWidth = length * (needles ? rng(0.13f, 0.24f) : rng(0.42f, 0.65f));
            const float curl = rng(-0.26f, 0.26f);
            const auto warmth = static_cast<std::uint8_t>(rng(0, 255));
            const auto lo = glm::max(glm::ivec2(0), glm::ivec2((center + 0.5f - length) * float(cell)));
            const auto hi = glm::min(glm::ivec2(cell - 1), glm::ivec2((center + 0.5f + length) * float(cell)));
            for (int y = lo.y; y <= hi.y; ++y) {
                for (int x = lo.x; x <= hi.x; ++x) {
                    const vec2 d = (vec2(x, y) + 0.5f) / float(cell) - 0.5f - center;
                    const float u = glm::dot(d, axis) / length;
                    const float v = glm::dot(d, vec2(-axis.y, axis.x)) / halfWidth - curl * u*u;
                    if (std::abs(v) > (1 - u*u) * (1 - 0.26f*u)) continue;
                    const float fold = v > 0 ? 0.062f : -0.062f;
                    auto* pixel = &image.data[((y + origin.y) * size + x + origin.x) * 4];
                    pixel[0] = static_cast<std::uint8_t>(255 * (tone + 0.048f * u + fold));
                    pixel[1] = warmth;
                    pixel[3] = 255;
                }
            }
        };
        const float hang = rng(0, tau);
        // Pairs at the rim give the silhouette projecting tips and sky gaps.
        for (int i = 0; i < 19; ++i) {
            const float a = tau * (i + rng(-0.27f, 0.27f)) / 19;
            const vec2 axis = direction(a);
            const float reach = rng(0.327f, 0.414f);
            leaf(axis * reach, a, needles ? 0.068f : 0.055f, rng(0.50f, 0.72f));
            for (int j = 1; j <= 6; ++j) {
                const float turn = a + (j % 2 ? 1 : -1) * rng(0.53f, 1.12f);
                const vec2 anchor = axis * (reach - 0.029f - 0.023f*j);
                const float length = needles ? rng(0.043f, 0.059f) : rng(0.033f, 0.046f);
                leaf(anchor + direction(turn) * length, turn, length, rng(0.38f, 0.65f));
            }
        }
        // Most leaves hang in the same direction. Overlap them from the tips
        // inward, varying the perimeter and patch density between cells.
        const int count = (needles ? 271 : 206) + 22 * (tile % 3);
        for (int i = count - 1; i >= 0; --i) {
            const float a = i * 2.399963f + hang;
            const float reach = 0.312f + 0.038f * std::sin(a*3 + hang) + 0.021f * std::cos(5*a);
            const vec2 center = direction(a) * (reach * std::sqrt(float(i) / count));
            const float turn = needles ? a + rng(-0.30f, 0.30f)
                                       : hang + 0.72f * std::sin(a - hang) + rng(-1.1f, 1.1f);
            const float length = needles ? rng(0.052f, 0.075f) : rng(0.037f, 0.053f);
            leaf(center, turn, length, rng(0.34f, 0.66f));
        }
    }
    return image;
}

struct Sculpt {
    Dice random;
    MeshData mesh;
    struct Lobe {
        vec3 center, size, tint;
        int samples;
        float canopyWeight;
        bool needles;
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

    struct Ring {
        vec3 p;
        float radius;
    };

    // Transport the cross section along the whole limb. Adjacent segments
    // share a ring even at the crook, so the bark has no exposed cut ends.
    template<std::size_t N>
    void wood(const Ring (&line)[N], unsigned sides, vec3 bark, bool trunk = false) {
        vec3 side = std::abs(glm::normalize(line[1].p - line[0].p).x) > 0.85f ? up : vec3(1,0,0);
        const float phase = random(0, tau);
        for (std::size_t j = 0; j < N; ++j) {
            const auto& a = line[j ? j - 1 : 0];
            const auto& b = line[j + 1 < N ? j + 1 : j];
            const vec3 axis = glm::normalize(b.p - a.p);
            side = glm::normalize(side - axis * glm::dot(axis, side));
            const vec3 across = glm::cross(axis, side);
            const float taper = (a.radius - b.radius) / glm::length(b.p - a.p);
            const vec3 p = line[j].p;
            const float root = trunk ? 1.0f - glm::smoothstep(0.0f, 0.93f, p.y) : 0.0f;
            const float shade = 1.0f - 0.41f * glm::smoothstep(2.9f, 5.3f, p.y);
            const vec3 pigment = glm::mix(bark, vec3(0.13f,0.155f,0.049f), root * 0.53f) * shade;
            const auto first = static_cast<unsigned>(mesh.vertices.size());
            for (unsigned k = 0; k < sides; ++k) {
                const float t = tau * k / sides;
                const float ridge = 0.72f * std::sin(5*t + phase) + 0.28f * std::cos(3*t - phase);
                const vec3 n = std::cos(t) * side + std::sin(t) * across;
                const float r = line[j].radius * (1 + ridge * (0.046f + 0.26f * root));
                point(p + r*n, n + axis * (taper + 0.24f * root), pigment * (0.97f + 0.15f * ridge));
                if (j) {
                    unsigned u = first + k, v = first + (k + 1) % sides;
                    quad(u - sides, v - sides, v, u);
                }
            }
        }
    }

    // Collect the whole canopy first. Occlusion and overlap depend on all
    // neighbouring lobes, including those on branches created later.
    void crown(vec3 center, vec3 size, vec3 tint, int sprays, float canopyWeight = 0.21f,
               bool needles = false) {
        lobes.push_back({center, size, tint, sprays, canopyWeight, needles});
    }

    // Project the upward ray through each ellipsoid. Its chord controls the
    // sky fill. Direct light still follows the sun and the shadow atlas.
    float skyAccess(vec3 p, const Lobe& own) const {
        float thickness = 0;
        for (const auto& other : lobes) {
            const vec3 d = (p - other.center) / other.size;
            if (&other != &own && glm::dot(d,d) < 0.54f) return 0; // buried
            const float h2 = 0.86f - d.x*d.x - d.z*d.z;
            if (h2 <= 0) continue;
            const float h = std::sqrt(h2);
            thickness += glm::clamp(h - d.y, 0.0f, 2*h) * other.size.y;
        }
        return 0.52f + 0.48f * std::exp(-0.42f * thickness);
    }

    void shadeFoliage() {
        struct Spray {
            vec3 root, normal, pigment;
            vec2 axis, uv, wind;
        };
        std::vector<Spray> sprays;
        for (const auto& lobe : lobes) {
            const auto& [center, size, tint, samples, weight, needles] = lobe;
            const bool bush = center.y < 2;
            const int count = samples;
            const float phase = random(0, tau);
            const float width = bush ? 0.238f : std::min(0.59f, 0.22f + 0.215f * size.x);
            const vec3 middle = up * (bush ? 0.35f : 5.35f);
            for (int i = 0; i < count; ++i) {
                const float y = 2 * (i + random(0.12f, 0.88f)) / count - 1;
                const float az = i * 2.399963f + phase + random(-0.14f, 0.14f);
                const vec3 n = radial(az) * std::sqrt(1 - y*y) + up * y;
                const float bulge = 1 + 0.078f * std::cos(6*n.x + 4*n.z + phase)
                    + 0.064f * std::sin(8*n.z - 5*n.y);
                // A deeper layer fills the centre without a solid sphere.
                // Smaller, sparse outliers keep the outer contour irregular.
                const bool inner = i % 5 == 0;
                const bool tip = !inner && random() < 0.19f;
                const float reach = inner ? random(0.48f, 0.72f) :
                    tip ? random(1.04f, 1.24f) : random(0.74f, 1.01f);
                vec3 p = center + n * size * (bulge * reach);
                if (needles) {
                    // Taper each tier at the top. The sprays farther out
                    // along a pine bough droop past the ones near the trunk.
                    const vec3 outward = vec3(n.x, 0, n.z);
                    p -= outward * (size.x * 0.32f * y);
                    const float slope = glm::dot(outward, center) / std::max(glm::length(vec2(center.x,center.z)), 0.01f);
                    p.y -= size.x * (0.43f * slope + (tip ? 0.24f : 0.02f));
                }
                if (bush && p.y < 0.07f) continue;
                const float open = skyAccess(p, lobe);
                if (open == 0) continue;

                // Blend the lobe normal with the broader tree silhouette. A
                // scaled bias keeps even tall, narrow profiles rounded.
                const vec3 offset = p - middle;
                vec3 normal = glm::normalize(n / size) +
                    offset * (std::min(0.72f, 1.95f * weight) / std::max(1.0f, glm::length(offset)));
                if (needles) {
                    normal = 0.47f * normal + glm::normalize(vec3(p.x, 0.5f, p.z));
                }
                const float angle = random(0, tau);
                const float radius = width * (inner ? 1.12f : tip ? 0.57f : random(0.73f, 1.10f));
                const vec2 axis = vec2(std::cos(angle), std::sin(angle)) * radius;
                constexpr int broadleaf = sprayGrid * (sprayGrid - 1);
                const int tile = needles ? broadleaf + int(random.bits() % sprayGrid)
                                         : int(random.bits() % broadleaf);
                const vec2 uv(tile % sprayGrid, tile / sprayGrid);
                const vec2 wind{0.024f * size.x, random(0.009f, 0.027f)};
                sprays.push_back({p, normal, tint * (open * random(0.93f, 1.07f)), axis, uv, wind});
            }
        }

        // Each lower LOD retains a subset of the same anchors. Enlarge those
        // cards so distant foliage keeps its volume instead of becoming gauze.
        const auto woodIndices = static_cast<unsigned>(mesh.indices.size());
        for (int level = 0; level < 3; ++level) {
            const auto first = static_cast<unsigned>(mesh.indices.size());
            if (level) {
                for (unsigned i = 0; i < woodIndices; ++i) {
                    const auto index = mesh.indices[i];
                    mesh.indices.push_back(index);
                }
            }
            const int stride = level == 0 ? 1 : level == 1 ? 3 : 9;
            const float gain = level == 0 ? 1.0f : level == 1 ? 1.43f : 2.03f;
            for (std::size_t i = 0; i < sprays.size(); i += stride) {
                const auto& s = sprays[i];
                const vec2 across = s.axis * gain;
                const vec2 along(-across.y, across.x);
                const auto id = static_cast<unsigned>(mesh.vertices.size());
                for (vec2 uv : {vec2(0,0), vec2(1,0), vec2(1,1), vec2(0,1)}) {
                    const vec2 corner = across * (2*uv.x - 1) + along * (2*uv.y - 1);
                    point(s.root, s.normal, s.pigment, 1, s.wind);
                    mesh.vertices.back().terrainMapping = glm::vec4((s.uv + uv) / float(sprayGrid), corner);
                }
                quad(id, id + 1, id + 2, id + 3);
            }
            const auto end = static_cast<unsigned>(mesh.indices.size());
            if (level == 0) part.indexCount = end;
            else part.lowerLods[level - 1] = {first, end - first};
        }
    }

    struct TreeProfile {
        Kind kind;
        vec3 tint, bark;
        float girth, forkHeight;
        vec3 heart;
    };

    void tree(const TreeProfile& tree) {
        const auto& [kind, tint, bark, girth, forkHeight, heart] = tree;
        // Keep the silhouette independent of how many cards each lobe samples.
        Dice growth{std::mt19937(random.bits())};
        const vec3 bend = radial(growth(0, tau)) * (kind == Pine ? 0.035f : 0.093f);
        const vec3 fork = vec3(heart.x * 0.45f, forkHeight, heart.z * 0.45f);
        const vec3 waist = fork * 0.52f + bend;
        const vec3 neck = glm::mix(fork, heart, 0.46f);
        wood({{-up * 0.54f, girth * 1.67f}, {vec3(0), girth * 1.54f},
              {waist * 0.27f, girth * 1.13f}, {waist * 0.61f, girth},
              {waist, girth * 0.92f}, {fork, girth * 0.76f},
              {neck, girth * 0.44f}, {heart, girth * 0.07f}}, 15, bark, true);
        solidIndices = static_cast<unsigned>(mesh.indices.size());

        // Allocate sprays by exposed area. Small, irregular tufts share the
        // lighting direction of the larger crown they grow from.
        const auto mass = [&](vec3 p, float r, float h, float weight = 0.21f) {
            const float tone = growth(0.92f, 1.05f) * (0.90f + 0.19f * glm::smoothstep(4.0f, 7.1f, p.y));
            const int cards = static_cast<int>(24 + 43 * r * (r + h));
            crown(p, {r, h, r * growth(0.91f, 1.06f)}, tint * tone, cards, weight, kind == Pine);
        };

        if (kind == Pine) {
            // Stagger drooping boughs around a continuous tapered leader.
            for (int j = 0; j < 5; ++j) {
                const float width = 1.04f - j * 0.15f, y = 3.08f + 1.22f * j;
                mass(up * y, width * 1.26f, 1.35f, 0.12f);
                const int count = 5 - j / 2;
                for (int i = 0; i < count; ++i) {
                    const auto d = radial(j * 1.53f + (i + growth(-0.15f, 0.15f)) * tau / count);
                    const auto tip = up * (y - growth(0.12f, 0.87f)) + d * width * growth(0.76f, 1.34f);
                    const auto base = up * (y + 0.09f);
                    wood({{base, 0.081f * width}, {glm::mix(base, tip, 0.53f) + 0.12f * up, 0.047f * width},
                          {tip, 0.008f}}, 5, bark);
                    mass(tip, width * 0.71f, 0.34f + width * 0.19f, 0.11f);
                }
            }
            mass(heart, 0.36f, 1.04f, 0.08f);
            return;
        }

        // Each scaffold branches from the lower trunk or the central leader
        // and ends inside the tuft it supports, with a fork at the elbow.
        const auto limb = [&](vec3 p, float r, float h, vec3 d) {
            const bool low = p.y < heart.y;
            const auto start = low ? glm::mix(waist, fork, growth(0.31f, 0.84f))
                                   : glm::mix(fork, heart, growth(0.23f, 0.66f));
            const auto across = glm::cross(up, d);
            const auto elbow = glm::mix(start, p, 0.59f) + across * growth(-0.29f, 0.29f) - up * 0.32f;
            const float thick = girth * (low ? growth(0.31f, 0.46f) : 0.29f);
            wood({{start, thick}, {glm::mix(start, elbow, 0.38f), thick * 0.94f},
                  {elbow, thick * 0.64f}, {glm::mix(elbow, p, 0.58f) + d * 0.08f, thick * 0.39f},
                  {p, 0.012f}}, 7, bark);
            const float sign = growth() > 0.5f ? 1.0f : -1.0f;
            const vec3 tuft = p + (d * 0.46f + across * sign * 0.62f) * r + up * (h * growth(-0.28f, 0.62f));
            if (low && kind != Birch) {
                const auto joint = glm::mix(elbow, tuft, 0.48f) - 0.12f * up;
                wood({{elbow, thick * 0.39f}, {joint, thick * 0.23f}, {tuft, 0.009f}}, 5, bark);
            }
            mass(p, r, h);
            if (kind != Birch) mass(tuft, 0.52f * r, 0.62f * h, 0.36f);
        };
        const auto tier = [&](int count, float y, float reach, float r, float h, float turn) {
            for (int i = 0; i < count; ++i) {
                const auto d = radial(turn + (i + growth(-0.11f, 0.11f)) * tau / count);
                const auto center = vec3(heart.x, y + growth(-0.24f, 0.21f), heart.z);
                const auto p = center + d * reach * growth(0.91f, 1.09f);
                const float k = growth(0.93f, 1.06f);
                limb(p, r * k, h * k, d);
            }
        };

        if (kind == Birch) {
            mass(heart, 0.88f, 1.41f);
            tier(3, 4.65f, 1.13f, 0.87f, 0.64f, 0.25f);
            tier(3, 6.10f, 0.89f, 0.78f, 0.76f, 1.07f);
            tier(2, 7.37f, 0.59f, 0.71f, 0.78f, 0.49f);
            mass({0.17f, 8.21f, -0.15f}, 0.67f, 0.89f);
        } else if (kind == Gold) {
            mass(heart, 1.47f, 1.91f);
            tier(4, 4.15f, 1.06f, 1.14f, 0.96f, 0.21f);
            tier(4, 5.65f, 0.94f, 1.08f, 1.10f, 0.94f);
            tier(3, 6.98f, 0.59f, 0.89f, 0.93f, 0.12f);
            mass({-0.11f, 7.83f, 0.19f}, 0.72f, 0.92f);
        } else {
            const bool high = kind == Lime;
            mass(heart, 1.94f, 1.59f);
            tier(high ? 5 : 6, high ? 5.27f : 5.03f, high ? 2.04f : 2.32f, 1.53f, 1.06f, 0.33f);
            tier(3, heart.y + 0.90f, 1.46f, 1.44f, 1.12f, 1.06f);
            mass(heart + vec3(-0.35f, 1.46f, 0.24f), 1.39f, 1.03f);
            if (high || kind == Swept) {
                limb({high ? 3.15f : 3.96f, 4.72f, -0.72f}, 1.24f, 0.87f, {1,0,0});
            }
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
            const float radius = random(0.021f, 0.041f);
            branch(base - up * 0.18f, head, 0.006f, 0.003f, {0.17f, 0.37f, 0.063f}, 3);
            const vec3 face = glm::normalize(up + axis);
            const vec3 petal = color * random(0.79f, 1.07f);
            for (int j = 0; j < 6; ++j) {
                vec3 dir = radial(j * tau / 6 + i);
                const vec3 along = glm::normalize(dir - face * glm::dot(dir, face));
                vec3 mid = head + along * radius + face * (radius * 0.30f);
                vec3 side = glm::cross(face, along) * radius * 0.51f;
                const vec3 normal = glm::normalize(face - along * 0.39f);
                unsigned id = point(head, face, {1.3f, 0.55f, 0.07f});
                point(mid + side, normal, petal);
                point(mid + (along * 0.48f + face * 0.39f) * radius, normal, petal);
                point(mid - side, normal, petal);
                quad(id, id + 1, id + 2, id + 3);
            }
        }
    }

    // Local +Z is forward. The wrist and pointed wingtip can move at
    // different angles while the body and split tail stay rigid.
    void swallow() {
        const auto feather = [&](float x, float y, float z) {
            return point({x,y,z}, up, {0.056f, 0.082f, 0.128f}, 0, {-2, 0});
        };
        const auto nose = feather(0, 0, 0.33f);
        const auto back = feather(0, 0.09f, 0);
        const auto belly = feather(0, -0.10f, 0);
        const auto tail = feather(0, 0, -0.27f);
        for (float s : {-1.0f,1.0f}) {
            const auto joint = feather(s * 0.098f, 0, 0);
            const auto wrist = feather(s * 0.33f, 0.055f, 0.16f);
            const auto trailing = feather(s * 0.30f, 0.055f, -0.113f);
            const auto tip = feather(s * 0.71f, 0.01f, -0.22f);
            const auto fork = feather(s * 0.15f, 0.04f, -0.53f);
            mesh.indices.insert(mesh.indices.end(), {
                nose, joint, back, nose, joint, belly, back, joint, tail, belly, joint, tail,
                joint, wrist, trailing, joint, trailing, tail, wrist, tip, trailing, joint, tail, fork});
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
        if (!lobes.empty()) {
            shadeFoliage();
            static const auto spray = leafSpray();
            mat.embeddedTexture = spray;
            mat.alphaCutoff = 0.42f;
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
    std::vector<Model> models(Count);
    Sculpt flock{Dice{std::mt19937(seed + Swallow)}, {}, {}};
    flock.swallow();
    models[Swallow].mesh = flock.finish("Meadow / swallows");
    // Include the orbit, bank and full wing stroke in frustum tests.
    auto& flight = models[Swallow].mesh.hierarchy;
    flight.boundsMinimum = vec3(-17, 15, -12);
    flight.boundsMaximum = vec3(17, 27, 12);
    constexpr Sculpt::TreeProfile trees[] = {
        // Leaf tint, bark, trunk radius, fork height, heart of the crown.
        {Oak,   {0.135f,0.355f,0.065f}, {0.30f,0.18f,0.125f}, 0.40f, 2.68f, { 0.12f,5.63f, 0.08f}},
        {Lime,  {0.180f,0.405f,0.073f}, {0.28f,0.17f,0.116f}, 0.39f, 2.93f, {-0.26f,6.14f, 0.13f}},
        {Gold,  {0.810f,0.486f,0.047f}, {0.36f,0.27f,0.215f}, 0.29f, 2.48f, { 0.04f,5.32f,-0.06f}},
        {Birch, {0.220f,0.398f,0.055f}, {0.55f,0.50f,0.345f}, 0.17f, 3.36f, { 0.15f,6.11f, 0.05f}},
        {Swept, {0.048f,0.211f,0.052f}, {0.26f,0.17f,0.118f}, 0.40f, 2.61f, { 0.82f,5.51f,-0.08f}},
        {Pine,  {0.042f,0.196f,0.110f}, {0.29f,0.13f,0.083f}, 0.30f, 3.14f, { 0.00f,9.07f, 0.00f}}
    };
    for (const auto& tree : trees) {
        Sculpt shape{Dice{std::mt19937(seed + tree.kind)}, {}, {}};
        shape.tree(tree);
        models[tree.kind].mesh = shape.finish("Meadow / canopy");
        models[tree.kind].solidIndices = shape.solidIndices;
    }
    for (int i = Shrub; i <= Butterfly; ++i) {
        Sculpt shape{Dice{std::mt19937(seed + i)}, {}, {}};
        if (i == Shrub) {
            for (int j = 0; j < 4; ++j) {
                shape.crown(radial(j * 2.4f) * 0.44f + up * (0.57f - 0.09f * j),
                            {0.78f, 0.66f, 0.68f}, {0.112f, 0.238f, 0.041f}, 122);
            }
            models[i].mesh = shape.finish("Meadow / shrub");
        } else if (i <= Slate) {
            shape.boulder(i == Stone ? 0.24f : -0.31f);
            models[i].mesh = shape.finish("Meadow / mossy rock");
        } else if (i == Butterfly) {
            shape.butterfly();
            models[i].mesh = shape.finish("Meadow / butterflies");
        } else {
            constexpr vec3 petals[] = {{1.14f,1.09f,0.91f}, {1.35f,0.29f,0.064f}, {0.21f,0.35f,1.10f}};
            shape.flowers(petals[i - White]);
            models[i].mesh = shape.finish("Meadow / flowers");
        }
        models[i].solidIndices = shape.solidIndices;
    }

    Dice dice{std::mt19937(seed)};
    auto place = [&](Kind kind, vec2 p, float size, float heading = -1.0f) {
        auto y = terrain.renderedHeightAtWorld(p);
        if (!y) return;
        auto m = glm::translate(glm::mat4(1), vec3(p.x, *y, p.y));
        m = glm::rotate(m, heading < 0 ? dice(0, tau) : heading, up);
        vec3 stretch(1);
        if (kind == Stone || kind == Slate) stretch = {1.07f, kind == Stone ? 1.07f : 0.91f, 0.93f};
        models[kind].instances.push_back(glm::scale(m, stretch * size));
    };
    const auto levelGround = [&](vec2 p, float maxRise) {
        return std::abs(height(p + vec2(1,0)) - height(p - vec2(1,0))) <= maxRise &&
               std::abs(height(p + vec2(0,1)) - height(p - vec2(0,1))) <= maxRise;
    };
    // Stagger the two framing trees. Turn the long limb out of the gap
    // between the gold tree, the smaller lime and the waterfall.
    place(Oak, {-8.6f, -11}, 0.93f, 0.54f);
    place(Swept, {12.2f, -12.8f}, 1.04f, 0.24f);
    place(Gold, {-4.5f, -21.6f}, 0.81f, 2.84f);
    place(Lime, {4.1f, -23.8f}, 0.78f, 1.92f);
    place(Pine, {11.7f, -26.8f}, 0.72f);
    place(Swept, {-21, -17}, 0.95f);
    place(Birch, {-18, -12}, 0.84f);
    place(Oak, {22, -19}, 1.13f);
    place(Birch, {18, -15}, 0.94f);
    place(Pine, {-17, 8}, 0.98f);
    place(Oak, {15, 5}, 1.04f);
    place(Gold, {9, 17}, 0.91f);
    place(Lime, {-6, 22}, 1.10f);
    place(Stone, {-3.7f, -6.2f}, 0.86f);
    place(Slate, {-3.1f, -5.9f}, 0.33f);
    place(Shrub, {-4.7f, -6.9f}, 0.87f);
    place(Slate, {-8.2f, -4.35f}, 1.06f);
    place(Stone, {-7.25f, -4.46f}, 0.52f);
    place(Slate, {7.45f, -9.7f}, 1.21f);
    place(Stone, {6.25f, -8.8f}, 0.61f);
    place(Shrub, {8.4f, -10.1f}, 1.13f);
    place(Shrub, {5.45f, -8.3f}, 0.81f);
    place(Shrub, {7.64f, -7.75f}, 0.59f);

    // A broken belt of low growth catches the shadows underneath the grove.
    for (vec2 base : {vec2(-14,-7), vec2(-9,-15), vec2(-3.0f,-17), vec2(9,-14), vec2(16,-7)}) {
        for (int i = 0; i < 8; ++i) {
            vec2 p = base + vec2(dice(-2.45f, 2.45f), dice(-1.6f, 1.6f));
            if (trailEdge(p) < 1.4f) continue;
            place(i == 0 ? Slate : Shrub, p, dice(0.49f,1.03f));
        }
    }

    // Give the trail an open sightline to the distant escarpment.
    for (int i = 0; i < groves; ++i) {
        const vec3 d = radial(i * 2.4f + dice(-0.32f, 0.32f));
        vec2 center = vec2(d.x,d.z) * dice(31, 129);
        for (int j = 0; j < 7; ++j) {
            vec2 p = center + vec2{dice(-11, 11), dice(-11, 11)};
            if (std::abs(trailOffset(p)) < 7 || glm::length(p) < 26) continue;
            if (p.y < 0 && p.x > 0.16f * p.y && p.x < -p.y * 0.42f) continue;
            if (height(p) > 24 || !levelGround(p, 1.15f)) continue;
            float v = dice();
            const Kind species = v < 0.05f ? Gold : v < 0.19f ? Birch : v < 0.39f ? Pine :
                                 v < 0.58f ? Lime : v < 0.77f ? Swept : Oak;
            place(species, p, dice(0.55f, 1.14f));
        }
    }
    place(Lime, {-13.8f, -32.5f}, 0.87f);
    place(Birch, {-11.8f, -34}, 0.82f);
    place(Gold, {-4.2f, -47}, 0.76f);
    place(Birch, {-3.7f, -56}, 0.56f);
    place(Lime, {-20,-40}, 1.03f);
    place(Oak, {-25,-31}, 1.07f);
    place(Swept, {-16,-27}, 0.79f);
    place(Slate, {-8.7f,-19}, 1.6f);
    place(Stone, {15.0f,-22.5f}, 1.79f);
    place(Slate, {14.5f,-21.0f}, 1.13f);
    place(Pine, {19, -39}, 0.76f);
    place(Oak, {23, -40}, 1.02f);
    dice.bits.seed(seed + 12);
    for (int i = 0; i < 78; ++i) {
        vec2 p{dice(-51, 51), dice(-51, 51)};
        if (trailEdge(p) < 3.1f || glm::length(p) < 14.5f) continue;
        float r = dice(0.52f, 2.23f);
        if (!levelGround(p, 0.95f)) continue;
        place(i % 2 ? Stone : Slate, p, r);
        place(Shrub, p + vec2(r * 0.91f, r * 0.54f), dice(0.64f, 1.65f));
        place(Stone, p - vec2(r, 0), r * 0.49f);
    }
    // Small stands on the skyline. Start on the valley side of each block
    // and move inwards to the first shelf high enough for that particular cap.
    dice.bits.seed(seed + 17);
    for (const auto& bluff : bluffs) {
        const vec2 outward = glm::normalize(bluff.center);
        const vec2 along{-outward.y, outward.x};
        const float breadth = glm::length(along * bluff.halfSize);
        const float depth = glm::length(outward * bluff.halfSize);
        if (bluff.top < 24) continue;
        for (float x = -0.76f * breadth; x < 0.76f * breadth; x += dice(4.1f, 7.7f)) {
            const int stand = 1 + static_cast<int>(dice(0, 3));
            for (int i = 0; i < stand; ++i) {
                const vec2 base = bluff.center + along * (x + i * 1.31f);
                for (float t = depth; t > -1; t -= 1.0f) {
                    const vec2 p = base - outward * t;
                    if (std::abs(height(p) - bluff.top) > 1.3f || !levelGround(p, 0.94f)) continue;
                    const float tree = dice();
                    place(tree < 0.22f ? Pine : tree < 0.56f ? Lime : Oak, p, dice(0.16f, 0.31f));
                    break;
                }
            }
        }
    }
    dice.bits.seed(seed + 26);
    for (int i = 0; i < 195; ++i) {
        float z = dice(-35, 31);
        float x = -trailOffset({0,z}) + (i % 2 ? 1 : -1) * (trailWidth * 0.5f + dice(0.75f, 7.5f));
        if (trailEdge({x,z}) < 0.72f) continue;
        place(i % 5 < 3 ? White : i % 5 == 3 ? Coral : Blue, {x,z}, dice(0.72f, 1.11f));
    }
    // Low drifts of mixed wildflowers, following the actual grass height.
    for (vec2 center : {vec2(-3.6f, 3.1f), vec2(-4.8f, 2.5f), vec2(3.8f, 2.7f), vec2(5.4f, 0.8f),
                        vec2(-8.6f,-6.2f), vec2(5.6f,-5.5f), vec2(11.0f,-6.5f)}) {
        for (int j = 0; j < 16; ++j) {
            const auto dir = radial(j * 2.4f);
            const vec2 p = center + vec2(dir.x * 1.45f, dir.z) * dice(0.18f, 1.34f);
            if (trailEdge(p) < 0.43f) continue;
            const float canopy = terrain.grassAtWorld(p).value().height;
            const Kind species = j % 4 == 0 ? White : j % 5 == 0 ? Blue : Coral;
            place(species, p, (0.44f + canopy * 1.12f) * dice(0.87f, 1.09f));
        }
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
    for (int i = 0; i < 7; ++i) {
        const vec2 orbit{4.0f + i * 2.15f, -58.0f + dice(-5, 5)};
        place(Swallow, orbit, dice(0.86f, 1.05f), 0.0f);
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
