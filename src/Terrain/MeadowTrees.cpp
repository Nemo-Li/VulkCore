// Procedural field planting adapted from Andrew DiZenzo's anime-meadow (MIT).
// The number stream and the order of rejection tests are part of the recipe.
#include "vulkcore/Terrain/MeadowTrees.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <string_view>
#include <stdexcept>
#include <type_traits>

namespace VulkCore::MeadowTrees {
namespace {

using glm::dvec3;
using glm::vec3;
using glm::vec4;
using std::uint32_t;
constexpr double tau = 2.0 * std::numbers::pi;
constexpr int pine = 4, tiers = 7;

struct Dice {
    std::uint64_t state;

    double next() {
        state = (state * 16807 + 11) % 2147483647;
        return static_cast<double>(state) / 2147483647.0;
    }
    double range(double a, double b) { return a + (b - a) * next(); }
    int pick(int count) { return static_cast<int>(next() * count); }
};

double pathX(double z) {
    return 2.6 * std::sin(z * 0.11 + 0.9) + 0.9 * std::sin(z * 0.27 + 2.0);
}

double blur(double x, double z) {
    const auto noise = [](int u, int v) {
        uint32_t k = static_cast<uint32_t>(u) * 374761393u + static_cast<uint32_t>(v) * 668265263u;
        k = (k ^ (k >> 13)) * 1274126177u;
        return ((k ^ (k >> 16)) & 65535u) / 65535.0;
    };
    const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(z));
    const double f = glm::smoothstep(0.0, 1.0, x - i), g = glm::smoothstep(0.0, 1.0, z - j);
    return glm::mix(glm::mix(noise(i, j), noise(i + 1, j), f),
                    glm::mix(noise(i, j + 1), noise(i + 1, j + 1), f), g);
}

} // namespace

double soilAt(double x, double z) {
    const double trail = 1.30 + 0.40 * std::sin(z * 0.23) - std::abs(x - pathX(z));
    const double clearing = 4.7 - std::hypot((x - 0.4) * 0.86, z + 1.2);
    const double side = x > 0 ? 1.15 - std::abs(z + 2.0 - 3.2 * std::sin(x * 0.085)) : -9;
    const double patches = (blur(x * 0.115 + 31, z * 0.115 + 17) - 0.735) * 15
                         - 9 * glm::smoothstep(24.0, 34.0, std::hypot(x, z));
    return std::max({trail, clearing, side, patches});
}

namespace {

dvec3 linear(int hex) {
    const auto channel = [](int value) {
        const double c = (value & 255) / 255.0;
        return c < 0.04045 ? c * 0.0773993808 : std::pow(c * 0.9478672986 + 0.0521327014, 2.4);
    };
    return {channel(hex >> 16), channel(hex >> 8), channel(hex)};
}

struct Mass {
    dvec3 center;
    double radius, height;
};

std::vector<Mass> coniferCrown() {
    std::vector<Mass> crown;
    for (int i = 0; i < tiers; ++i) {
        const double t = double(i) / (tiers - 1);
        crown.push_back({{0, 3.55 + 5.75 * std::pow(t, 0.94), 0},
                         glm::mix(1.08, 0.24, t), glm::mix(0.48, 0.78, t)});
    }
    for (int i = 0; i < tiers - 1; ++i) {
        const int count = i < 2 ? 7 : i < 4 ? 6 : 5;
        const double width = crown[i].radius, y = crown[i].center.y;
        for (int j = 0; j < count; ++j) {
            const double a = i * 1.9 + (j + 0.22 * std::sin(i * 5 + j * 3.7)) / count * tau;
            const double r = width * (1.46 + 0.22 * std::sin(j * 2.3 + i));
            crown.push_back({{r * std::cos(a), y - 0.38 - 0.10 * std::sin(j * 4.1 + i * 2),
                              r * std::sin(a)}, width * 0.58, 0.25});
        }
    }
    return crown;
}

// Crown ellipsoids are in metres in the tree's local frame. The first is the leader.
const std::vector<Mass> crowns[] = {
    {{{0.1,5.7,0},2,1.55}, {{2.35,4.85,0.35},1.55,1.08}, {{1,4.70,2.15},1.5,1},
     {{-1.45,4.95,1.85},1.45,1.1}, {{-2.50,4.75,-0.35},1.55,1.02}, {{-0.95,5,-2.20},1.45,1.1},
     {{1.45,4.8,-1.9},1.5,1.05}, {{1.2,6.55,0.95},1.35,1.1}, {{-1.25,6.6,0.55},1.4,1.15},
     {{0.15,6.5,-1.3},1.35,1.05}, {{0.05,7.35,0.05},1.3,0.95}},
    {{{-0.3,6.1,0.1},1.9,1.7}, {{1.75,5.35,0.75},1.5,1.1}, {{0.25,5.1,1.95},1.45,1.05},
     {{-1.95,5.3,1},1.45,1.1}, {{-1.7,5.05,-1.35},1.45,1}, {{0.75,5.25,-1.8},1.5,1.1},
     {{3.15,4.55,-0.45},1.25,0.86}, {{0.75,7.15,0.7},1.35,1.1}, {{-1.15,7.3,-0.2},1.35,1.1},
     {{0.2,7.25,-1},1.25,1}, {{-0.15,8.1,0.15},1.15,0.85}},
    {{{0.8,5.5,0.1},1.85,1.45}, {{2.7,5.25,0.55},1.5,1.1}, {{3.9,4.75,-0.35},1.15,0.85},
     {{1.55,4.8,2},1.4,1}, {{-0.75,4.8,1.55},1.4,0.95}, {{-1.85,5.05,-0.25},1.35,1},
     {{0.05,4.85,-1.95},1.45,1}, {{2.2,5.05,-1.65},1.35,1}, {{1.75,6.5,0.45},1.4,1.1},
     {{-0.15,6.45,0.25},1.4,1.1}, {{0.95,6.45,-1.05},1.25,0.95}, {{0.75,7.2,0.05},1.1,0.8}},
    {{{0,5.15,0},1.55,1.9}, {{1,4.05,0.25},1.1,0.9}, {{-0.2,4.1,1.05},1.1,0.88},
     {{-1.02,3.95,-0.15},1.12,0.9}, {{0.15,4.15,-1.02},1.08,0.88}, {{0.72,5.45,0.75},1.1,1},
     {{-0.78,5.6,0.62},1.08,1.02}, {{-0.62,5.4,-0.8},1.1,1}, {{0.8,5.65,-0.62},1.08,1.02},
     {{0.35,6.75,0.42},0.92,0.95}, {{-0.45,6.9,-0.05},0.92,0.95}, {{0.28,6.7,-0.48},0.9,0.95},
     {{0.02,7.85,0},0.66,0.9}},
    coniferCrown(),
    {{{0.05,6.25,0},0.92,1.35}, {{1,4.7,0.35},0.86,0.62}, {{-0.8,5.05,0.7},0.88,0.66},
     {{0.1,5.25,-1},0.86,0.66}, {{-1.2,4.1,-0.35},0.62,0.44}, {{-0.8,6.2,-0.5},0.82,0.7},
     {{0.8,6.45,0.25},0.8,0.72}, {{-0.1,7.1,0.6},0.78,0.72}, {{0.05,8.2,0},0.64,0.88}}
};

struct Species {
    dvec3 fork;
    double radius;
    int leaves, bark, count;
    double spray;
};
constexpr Species species[] = {
    {{0.10,2.75,0.05}, 0.40, 0x569E40, 0, 1500, 1.20},
    {{-0.10,2.95,0},   0.40, 0x4D9A49, 0, 1500, 1.20},
    {{0.42,2.60,0.05}, 0.40, 0x61A33C, 0, 1500, 1.20},
    {{0.04,2.40,0},    0.29, 0xD1A724, 1, 1250, 1.05},
    {{0,9.2,0},        0.30, 0x2F7658, 2, 1500, 0.92},
    {{0.12,3.35,0.05}, 0.17, 0x85AC2D, 3,  900, 0.92}
};

struct Spray {
    vec4 mass, offset, skin, paint;
};

struct Bark {
    vec3 point, normal, radial;
    vec4 grain;
};

struct Plant {
    vec3 root{};
    int bark = 0;
    float reach = 0;
    std::vector<Spray> foliage;
    std::vector<Bark> wood;
    std::vector<uint32_t> indices;
    size_t trunkVertices = 0, trunkIndices = 0;
};

// Intersection length of the *forward* half-ray with an ellipsoid mapped to
// a sphere. Rays starting in a crown contribute just the distance to the exit.
double chord(double a, double b, double c) {
    const double disc = b * b - a * c;
    if (disc <= 0) return 0;
    const double root = std::sqrt(disc);
    return (std::max(0.0, root - b) - std::max(0.0, -root - b)) / a;
}

void cover(Plant& plant, std::span<const Mass> masses, size_t heavy, dvec3 middle,
           dvec3 tint, double reach, double size, int count, Dice& dice,
           std::optional<double> shrubDelay = std::nullopt) {
    struct Ellipsoid {
        dvec3 inv, light;
        double lightSquared;
    };
    const dvec3 sun = glm::normalize(dvec3(-0.60, 0.70, 0.38));
    std::vector<Ellipsoid> ellipsoids;
    double area = 0;
    for (const auto& m : masses) {
        const dvec3 inv = 1.0 / dvec3(m.radius, m.height, m.radius);
        const dvec3 light = sun * inv;
        ellipsoids.push_back({inv, light, glm::dot(light, light)});
        area += m.radius * (m.radius + m.height);
    }

    plant.reach = float(reach);
    plant.foliage.reserve(count);
    double crest = 0;
    for (const auto& m : masses.first(heavy)) crest = std::max(crest, m.center.y);
    std::vector<size_t> neighbors;
    for (const auto& m : masses) {
        const double wake = shrubDelay ? *shrubDelay + m.center.y * 0.12 : 0.34 + 0.40 * m.center.y / crest;
        neighbors.clear();
        for (size_t j = 0; j < masses.size(); ++j) {
            const auto& other = masses[j];
            if (&other != &m && glm::distance(other.center, m.center) < 1.2 * (other.radius + m.radius))
                neighbors.push_back(j);
        }
        const int samples = static_cast<int>(std::round(count * m.radius * (m.radius + m.height) / area));
        const double turn = dice.range(0, 6.28);
        const dvec3 radii(m.radius, m.height, m.radius);
        for (int i = 0; i < samples; ++i) {
            const double v = 1 - 2 * (i + dice.range(0.1, 0.9)) / samples;
            const double a = turn + i * 2.39996 + dice.range(-0.25, 0.25);
            const double f = std::sqrt(1 - v * v);
            const double lump = 1 + 0.10 * std::sin(a * 3 + turn) * f
                                  + 0.09 * std::sin(a * 5 - v * 6 + turn * 2) * f;
            const bool inner = i % 5 == 4, sprig = !inner && dice.next() < 0.10;
            const double distance = (inner ? dice.range(0.52, 0.72) :
                                     sprig ? dice.range(1.05, 1.16) : dice.range(0.82, 1.03)) * lump;
            const dvec3 offset = dvec3(std::cos(a) * f, v, std::sin(a) * f) * radii * distance;
            const dvec3 p = m.center + offset;
            if (shrubDelay && p.y < 0.02 + size * 0.18) continue;
            if (std::any_of(neighbors.begin(), neighbors.end(), [&](size_t j) {
                const dvec3 q = (p - masses[j].center) * ellipsoids[j].inv;
                return glm::dot(q, q) < 0.5476;
            })) continue;

            double shadow = 0, overhead = 0;
            for (size_t j = 0; j < heavy; ++j) {
                const auto& e = ellipsoids[j];
                const dvec3 q = (p - masses[j].center) * e.inv;
                const double c = glm::dot(q, q) - 0.9;
                shadow += chord(e.lightSquared, glm::dot(q, e.light), c);
                overhead += chord(e.inv.y * e.inv.y, q.y * e.inv.y, c);
            }
            const dvec3 outward = p - middle;
            const dvec3 normal = glm::normalize(glm::normalize(offset / radii) * 0.72
                + outward / (glm::length(outward) + 0.001) * 0.38 + dvec3(0, 0.06, 0));
            const double dim = 0.52 + 0.48 * std::exp(-overhead * 0.9 / reach);
            const double low = shrubDelay ? 0.66 + 0.34 * std::min(1.0, p.y / (reach * 0.55)) : 1;
            dvec3 color = tint * (dim * low * dice.range(0.90, 1.10));
            const double delay = wake + dice.range(0, 0.05);
            const double width = size * (inner ? 1.15 : sprig ? dice.range(0.55, 0.72) : dice.range(0.72, 1.16));
            color.r *= dice.range(0.92, 1.08);
            plant.foliage.push_back({vec4(m.center, delay), vec4(offset, width),
                vec4(normal, std::exp(-shadow * 1.5 / reach)), vec4(color, dice.next())});
        }
    }
}

struct Ring {
    dvec3 center;
    double radius, shade;
};

struct Curve {
    dvec3 a, b, c, d;
    dvec3 at(double t) const {
        const double u = 1 - t;
        return a * (u*u*u) + b * (3*u*u*t) + c * (3*u*t*t) + d * (t*t*t);
    }
};

struct Wood {
    Plant& plant;
    Dice& dice;
    std::span<const Mass> leaves;

    double exposure(dvec3 p) const {
        double nearest = 9;
        for (const auto& m : leaves) {
            const dvec3 q = (p - m.center) / dvec3(m.radius, m.height, m.radius);
            nearest = std::min(nearest, glm::dot(q, q));
        }
        return glm::smoothstep(0.86, 1.30, std::sqrt(nearest));
    }

    // Transport the previous ring's frame along the spine to avoid twists.
    // The grain runs continuously across the seam and along the whole limb.
    void tube(std::span<const Ring> rings, uint32_t sides, double flare, bool collar = false) {
        dvec3 side(1, 0, 0);
        const double phase = dice.range(0, tau), grain = dice.range(0, 40);
        const double width = std::max(0.55, rings.front().radius * 6.5);
        double along = grain;
        for (size_t i = 0; i < rings.size(); ++i) {
            const auto& prev = rings[i ? i - 1 : i];
            const auto& ring = rings[i];
            const auto& next = rings[std::min(i + 1, rings.size() - 1)];
            const dvec3 tangent = glm::normalize(next.center - prev.center);
            side = glm::normalize(side - tangent * glm::dot(side, tangent));
            const dvec3 over = glm::cross(tangent, side);
            along += glm::distance(ring.center, prev.center);
            const double taper = (prev.radius - next.radius) /
                                 std::max(0.05, glm::distance(prev.center, next.center));
            const double blend = collar ? 0.9 * (1 - glm::smoothstep(width * 0.10, width * 0.75, along - grain)) : 0;
            const double root = flare * std::exp(-std::max(0.0, ring.center.y) / 0.42);
            const double lift = std::clamp(taper + root * 0.9, -0.6, 1.2);
            for (uint32_t k = 0; k <= sides; ++k) {
                const double a = double(k) / sides * tau, c = std::cos(a), s = std::sin(a);
                const double ridge = std::cos(a * 5 + phase) * 0.6 + std::cos(a * 3 - phase) * 0.4;
                const double radius = ring.radius * (1 + root * (0.62 + 0.55 * ridge) + flare * 0.055 * ridge);
                const dvec3 out = side * c + over * s;
                const dvec3 p = ring.center + out * radius;
                dvec3 normal = (out + tangent * lift) / std::hypot(1.0, lift);
                if (blend > 0) {
                    const dvec3 away = (p - rings.front().center) * dvec3(1, 0, 1);
                    if (glm::dot(away, away) > 0)
                        normal = glm::normalize(glm::mix(normal, glm::normalize(away), blend));
                }
                const auto id = static_cast<uint32_t>(plant.wood.size());
                plant.wood.push_back({vec3(p), vec3(normal), vec3(out * radius),
                                      vec4(c * width, s * width, along, ring.shade)});
                if (i && k) {
                    const auto q = id - sides - 1;
                    plant.indices.insert(plant.indices.end(), {q-1, q, id-1, id-1, q, id});
                }
            }
        }
        if (flare > 0) {
            plant.trunkVertices = plant.wood.size();
            plant.trunkIndices = plant.indices.size();
        }
    }

    void limb(Curve curve, int steps, double thick, double thin, uint32_t sides, double collar, double shade) {
        // Two additional rings seal the cut at the joint and round its collar.
        std::array<Ring, 9> line;
        for (int i = -1; i <= steps; ++i) {
            const double t = i < 0 ? 0 : i == 0 ? 0.05 : double(i) / steps;
            dvec3 p = curve.at(t);
            if (i > 0 && i < steps) {
                p.x += dice.range(-0.5, 0.5) * thick;
                p.y += dice.range(-0.4, 0.4) * thick;
                p.z += dice.range(-0.5, 0.5) * thick;
            }
            const double radius = i < 0 || i == steps ? 0.004 :
                glm::mix(thick, thin, std::pow(t, 0.7)) *
                (1 + collar * std::exp(-t * 7) * glm::smoothstep(0.03, 0.16, t));
            line[i + 1] = {p, radius, shade * (leaves.empty() ? 1 - glm::smoothstep(0.40, 0.85, t) : exposure(p))};
        }
        tube(std::span(line).first(steps + 2), sides, 0, collar > 0);
    }

    void conifer(std::span<const Mass> masses, double size, bool close) {
        const int rings = close ? 10 : 4;
        const double lean = dice.range(-0.10, 0.10) * size;
        std::vector<Ring> line;
        for (int i = 0; i <= rings; ++i) {
            const double t = double(i) / rings, y = glm::mix(-0.45, 9.6 * size, t);
            line.push_back({{lean * std::sin(t * std::numbers::pi), y, 0},
                i == rings ? 0.004 : species[pine].radius * size * std::pow(1 - t, 0.85),
                1 - glm::smoothstep(2.6 * size, 4.2 * size, y) * 0.75});
        }
        tube(line, close ? 12 : 6, 0.65);
        for (size_t i = tiers; i < (close ? masses.size() : tiers + 4); ++i) {
            const dvec3 p = masses[i].center, start(0, p.y + 0.34 * size, 0), end = p * dvec3(0.9, 1, 0.9);
            const dvec3 bend = (start + end) * 0.5 + dvec3(0, 0.16 * size, 0);
            limb({start, bend, bend, end}, close ? 3 : 2, 0.075 * size, 0.02 * size, close ? 5 : 3, 0, 0.7);
        }
        for (int i = 0; i < (close ? 5 : 2); ++i) {
            const double a = dice.range(0, tau);
            const dvec3 start(0, dice.range(1.5, 3.0) * size, 0);
            const dvec3 d = dvec3(std::cos(a), 0.22, std::sin(a)) * (dice.range(0.5, 0.95) * size);
            limb({start, start + d * 0.4, start + d * 0.7, start + d}, 2,
                 0.055 * size, 0.02 * size, close ? 5 : 3, 0, 1);
        }
    }

    void broadleaf(std::span<const Mass> masses, double size, dvec3 fork, dvec3 sway, double thick) {
        const bool close = !leaves.empty();
        const int rings = close ? 9 : 4, top = close ? 3 : 1;
        const dvec3 heart = masses.front().center;
        std::vector<Ring> line;
        for (int i = 0; i <= rings; ++i) {
            const double t = double(i) / rings, h = t * t * 0.35 + t * 0.65;
            dvec3 p = fork * h;
            p.y = glm::mix(-0.45, fork.y, h);
            p += sway * (std::sin(h * std::numbers::pi) * 1.2);
            line.push_back({p, thick * (1 - 0.26 * h), 0});
        }
        for (int i = 1; i <= top; ++i) {
            const double t = double(i) / top;
            line.push_back({glm::mix(fork, heart, t * 0.9), i == top ? 0.004 : thick * glm::mix(0.66, 0.20, t), 0});
        }
        for (auto& ring : line) {
            ring.shade = close ? exposure(ring.center) :
                1 - glm::smoothstep(fork.y + 0.3 * size, heart.y - 0.2 * size, ring.center.y);
        }
        tube(line, close ? 15 : 6, 0.85);

        for (size_t i = 1; i < (close ? masses.size() : 5); ++i) {
            const auto& m = masses[i];
            const bool low = m.center.y < heart.y;
            const dvec3 end = m.center - dvec3(0, m.height * 0.15, 0);
            const double flat = std::hypot(end.x - fork.x, end.z - fork.z);
            const dvec3 start = low ? fork * dice.range(0.68, 1.0) : glm::mix(fork, heart, dice.range(0.25, 0.55));
            const dvec3 out = (end - start) * dvec3(1, 0, 1) / std::max(0.1, flat);
            const double rise = end.y - start.y;
            const Curve branch{start, start + out * (flat * 0.34) + dvec3(0, rise * 0.22, 0),
                end - out * (flat * 0.30) - dvec3(0, rise * 0.30, 0), end};
            const double girth = thick * (!low ? 0.28 : i % 2 ? dice.range(0.28, 0.36) : dice.range(0.46, 0.58));
            limb(branch, close ? 7 : 3, girth, girth * 0.20, close ? 8 : 4, 0.55, 1);
            if (!close || !low) continue;
            for (const int sign : {-1, 1}) {
                const dvec3 from = branch.at(dice.range(0.42, 0.68));
                const dvec3 tip = m.center + dvec3(-out.z, 0, out.x) * (sign * m.radius * 0.62)
                    + dvec3(0, dice.range(-0.15, 0.35) * m.height, 0);
                const dvec3 half = (from + tip) * 0.5 - dvec3(0, 0.12 * size, 0);
                limb({from, half, half, tip}, 3, girth * 0.34, girth * 0.10, 5, 0, 0.6);
            }
        }
    }
};

Plant grow(int kind, double size, double turn, bool close, Dice& dice) {
    const auto& profile = species[kind];
    const double c = std::cos(turn), s = std::sin(turn);
    const auto rotate = [&](dvec3 p) { return dvec3(p.x*c + p.z*s, p.y, p.z*c - p.x*s) * size; };
    const dvec3 drop(0, close ? 0 : 0.5, 0);
    const size_t count = crowns[kind].size();
    std::vector<Mass> masses;
    masses.reserve(count * 4);
    dvec3 middle(0);
    for (const auto& m : crowns[kind]) {
        const dvec3 p = rotate(m.center - drop);
        const double k = size * dice.range(0.94, 1.06);
        masses.push_back({p, m.radius * k, m.height * k});
        middle += p / double(count);
    }
    middle.y = masses.front().center.y - 0.4 * size;
    if (close && kind != pine) {
        for (size_t i = 0; i < count; ++i) {
            const auto& m = masses[i];
            for (int j = 0; j < 3; ++j) {
                const double a = dice.range(0, tau), v = dice.range(-0.25, 0.85);
                const double f = std::sqrt(1 - v * v) * 0.74, k = dice.range(0.40, 0.56);
                const dvec3 offset(std::cos(a)*f*m.radius, v*0.74*m.height, std::sin(a)*f*m.radius);
                masses.push_back({m.center + offset, m.radius * k, m.height * k * 1.1});
            }
        }
    }

    Plant plant;
    plant.bark = profile.bark;
    const dvec3 tint = linear(profile.leaves) * dice.range(0.92, 1.10);
    const int samples = close ? profile.count : kind == pine ? 420 : kind == 5 ? 250 : 330;
    const double width = close ? profile.spray : kind >= pine ? 1.35 : kind == 3 ? 1.65 : 2.0;
    cover(plant, masses, kind == pine ? tiers + 7 : count, middle, tint,
          (kind > 2 ? 2.4 : 3.3) * size, width * size, samples, dice);

    const std::span<const Mass> main(masses.data(), count);
    Wood wood{plant, dice, {}};
    if (kind == pine) {
        wood.conifer(main, size, close);
    } else {
        if (close) wood.leaves = main;
        const dvec3 sway{dice.range(-0.12, 0.12), 0, dice.range(-0.12, 0.12)};
        wood.broadleaf(main, size, rotate(profile.fork - drop), rotate(sway), profile.radius * size);
    }
    return plant;
}

struct Grove {
    double x, z, wide;
    std::string_view trees;
};
constexpr Grove groves[] = {
    {-31,-20,5,"OELOE"}, {-24,-37,6,"PPOPE"}, {-43,-44,8,"OOBEOLE"}, {-30,-66,9,"PPOEPLP"},
    {-62,-58,11,"OOEGLOEE"}, {27,-27,5,"OELOB"}, {36,-45,7,"PEOPEPO"}, {24,-62,6,"OEBE"},
    {52,-62,10,"OOGOEGOE"}, {36,-92,11,"EOOEOLO"}, {-38,-98,11,"OELPOGL"}, {38,-4,6,"GEgOG"},
    {58,-22,9,"OGEPOP"}, {35,22,6,"OBlEG"}, {56,30,9,"POGPOE"}, {-38,6,6,"OLEGG"},
    {-60,-12,9,"PLOOEP"}, {-34,28,6,"BGBlB"}, {-58,38,9,"OGELO"}, {14,38,6,"PEPO"},
    {-14,42,7,"OGEG"}, {40,58,10,"OEOGG"}, {-30,66,10,"OOLEO"}
};

struct Palette {
    std::string_view kinds, barks;
    std::span<const int> colors;
};

Palette palette(char sort) {
    static constexpr int green[]{0x569E40,0x4D9A49,0x61A33C,0x3D8846,0x3F905B,0x6EAA3A};
    static constexpr int gold[]{0xD1A724,0xD49D1F,0xCDB129}, lime[]{0x89AB2A,0x7DAA30};
    static constexpr int teal[]{0x2F7658,0x35714C,0x296E5E}, birch[]{green[2],green[5]};
    switch (sort) {
    case 'E': return {"3", "10", green};
    case 'B': return {"5", "3", birch};
    case 'P': return {"4", "2", teal};
    case 'L': return {"30", "10", lime};
    case 'l': return {"5", "3", lime};
    case 'G': return {"330", "10", gold};
    case 'g': return {"5", "3", gold};
    default:  return {"012", "001", green};
    }
}

vec3 foot(const Meadow& recipe, double x, double z) {
    return {float(x), recipe.height({float(x), float(z)}), float(z)};
}

struct Footprint { double x, z, radius; };

void trees(std::vector<Plant>& plants, const Meadow& recipe) {
    Dice dice{recipe.seed};
    for (const auto& t : clearingTrees) {
        auto& tree = plants.emplace_back(grow(t.kind, t.size, t.turn, true, dice));
        tree.root = foot(recipe, t.x, t.z);
    }
    // Each silhouette is grown once. Keep a cumulative spray offset so that
    // thinning a distant copy picks the same leaves as the shared source buffer.
    struct Pattern {
        Plant shape;
        size_t first;
    };
    std::array<Pattern, 18> patterns{};
    std::vector<Footprint> taken;
    size_t total = 0;
    const auto place = [&](double x, double z, double size, char letter) {
        const Palette sort = palette(letter);
        const int kind = sort.kinds[dice.pick(int(sort.kinds.size()))] - '0';
        const int way = dice.pick(kind < 3 ? 3 : 2);
        auto& pattern = patterns[kind * 3 + way];
        if (pattern.shape.wood.empty()) {
            pattern.shape = grow(kind, 1, way * 2.1 + kind, false, dice);
            pattern.first = total;
            total += pattern.shape.foliage.size();
        }
        const Plant& source = pattern.shape;
        dvec3 tint = linear(sort.colors[dice.pick(int(sort.colors.size()))]) / linear(species[kind].leaves);
        tint *= dice.range(0.90, 1.10);
        const double tall = dice.range(0.88, 1.16);
        tint.r *= dice.range(0.92, 1.08);
        const dvec3 scale(size, size * tall, size);
        const double share = std::hypot(x, z) < 50 ? 1 : 0.42;
        const double shift = glm::fract(x * 7.31 + 1000);
        auto& tree = plants.emplace_back();
        tree.root = foot(recipe, x, z);
        tree.reach = float(source.reach * size);
        tree.foliage.reserve(source.foliage.size());
        for (size_t i = 0; i < source.foliage.size(); ++i) {
            if (glm::fract(double(pattern.first + i) * 0.618034) >= share) continue;
            const auto& leaf = source.foliage[i];
            tree.foliage.push_back({vec4(dvec3(leaf.mass) * scale, leaf.mass.w),
                vec4(dvec3(leaf.offset) * scale, leaf.offset.w * (size / std::sqrt(share))), leaf.skin,
                vec4(dvec3(leaf.paint) * tint, glm::fract(leaf.paint.w + shift))});
        }
        tree.bark = sort.barks[dice.pick(int(sort.barks.size()))] - '0';
        const double stout = size * (glm::mix(0.72, 1.15, (size - 0.6) / 0.9) * dice.range(0.85, 1.20));
        tree.wood.reserve(source.wood.size());
        for (const auto& b : source.wood) {
            const dvec3 radial(b.radial);
            const vec3 p((dvec3(b.point) - radial) * scale + radial * stout);
            tree.wood.push_back({p, b.normal, {}, b.grain});
        }
        tree.indices = source.indices;
        tree.trunkIndices = source.trunkIndices;
        tree.trunkVertices = source.trunkVertices;
        taken.push_back({x, z, size * (kind < 3 ? 2.4 : 1.6)});
    };
    const int groups = std::clamp(recipe.groves, 0, int(std::size(groves)));
    for (int j = 0; j < groups; ++j) {
        const auto& g = groves[j];
        for (size_t i = 0; i < g.trees.size(); ++i) {
            const char sort = g.trees[i];
            const double age = 1 - double(i) / double(g.trees.size() - 1);
            const double size = std::clamp(glm::mix(0.68, 1.28, age) + dice.range(-0.14, 0.20), 0.58, 1.5);
            const double room = size * (sort == 'O' || sort == 'L' ? 2.4 : 1.6);
            for (int attempt = 0; attempt < 14; ++attempt) {
                const double a = dice.range(0, tau);
                const double spread = g.wide * std::sqrt(dice.next());
                const double r = spread * dice.range(0.6, 1.25);
                const double x = g.x + std::cos(a) * r, z = g.z + std::sin(a) * r;
                if (std::hypot(x, z) < 31 || std::abs(x - pathX(z)) < (z < 0 ? 13 : 8)) continue;
                if (std::any_of(taken.begin(), taken.end(), [&](const auto& t) {
                    return std::hypot(t.x - x, t.z - z) < (t.radius + room) * 0.86;
                })) continue;
                place(x, z, size, sort);
                break;
            }
        }
    }
    place(-9.5, -60, 0.62, 'G');
    place(-12.6, -65, 0.90, 'G');
    place(13.6, -49, 0.60, 'P');
    place(16.4, -53, 0.80, 'P');
    place(-20.5, -52, 1.05, 'P');
    place(-17.6, -49, 0.72, 'P');
}

void shrubs(std::vector<Plant>& plants, const Meadow& recipe) {
    constexpr dvec3 tints[]{{0.118,0.290,0.038}, {0.085,0.350,0.050}, {0.052,0.320,0.105}};
    Dice dice{90210ull + recipe.seed - 4711};
    std::vector<Footprint> taken;
    const auto place = [&](double x, double z, double r, int tint, bool tall) {
        if (std::hypot(x, z) < 11 || soilAt(x, z) > -r * 0.75 - 0.35) return;
        for (const auto& t : clearingTrees) if (std::hypot(t.x - x, t.z - z) < 0.45 + r * 0.55) return;
        for (const auto& p : taken) if (std::hypot(p.x - x, p.z - z) < (p.radius + r) * 0.62) return;
        for (const auto& k : rocks) if (std::hypot(k.x - x, k.z - z) < k.r + r * 0.35) return;
        taken.push_back({x, z, r});
        auto& bush = plants.emplace_back();
        bush.root = foot(recipe, x, z);
        std::vector<Mass> masses;
        if (tall) {
            const double h = r * dice.range(1.9, 2.5), turn = dice.range(0, tau);
            masses.push_back({{dice.range(-0.12,0.12)*r, h*0.68, dice.range(-0.12,0.12)*r}, r*0.46, h*0.27});
            for (int i = 0; i < 4; ++i) {
                const double a = turn + (i + dice.range(-0.3, 0.3)) * 0.25 * tau;
                const double t = dice.range(0.26, 0.54), out = r * dice.range(0.40, 0.62);
                masses.push_back({{std::cos(a)*out, h*t, std::sin(a)*out},
                                  r*dice.range(0.36,0.48), h*dice.range(0.15,0.21)});
            }
            Wood stems{bush, dice, {}};
            for (const auto& m : masses) {
                const dvec3 p = m.center;
                stems.limb({{p.x*0.12, -0.2, p.z*0.12}, p*dvec3(0.4,0.3,0.4),
                            p*dvec3(0.8,0.6,0.8), p}, 3, 0.034*h, 0.010*h, 5, 0.3, 0.8);
            }
        } else {
            const double h = r * dice.range(0.72, 0.95), turn = dice.range(0, tau);
            const int count = r > 0.62 ? 4 : 3;
            masses.push_back({{0, h*0.50, 0}, r*0.74, h*0.62});
            for (int i = 0; i < count; ++i) {
                const double a = turn + (i + dice.range(-0.25,0.25)) / count * tau;
                const double k = dice.range(0.40, 0.58);
                masses.push_back({{std::cos(a)*r*0.60, h*dice.range(0.26,0.46), std::sin(a)*r*0.60},
                                  r*k, h*k*0.95});
            }
        }
        const dvec3 paint = tints[tint] * dice.range(0.90, 1.12);
        const double delay = dice.range(0.02, 0.22);
        const dvec3 center(0, tall ? masses.front().center.y * 0.5 : -0.1, 0);
        const int count = static_cast<int>(std::round((tall ? 135 : 95) * (0.55 + r * 0.6)));
        cover(bush, masses, masses.size(), center, paint, r * (tall ? 1.1 : 0.95),
              tall ? 0.60 : 0.36 + r * 0.34, count, dice, delay);
    };
    for (const auto& t : clearingTrees) {
        const double turn = dice.range(0, tau);
        const int hue = dice.pick(3);
        for (int i = 0; i < 5; ++i) {
            const double a = turn + i * 0.62 + dice.range(-0.2, 0.2);
            const double d = t.size * dice.range(1.0, 2.3), r = dice.range(0.42, 0.82);
            place(t.x + std::cos(a)*d, t.z + std::sin(a)*d, r, (hue + (dice.next() < 0.3)) % 3, false);
        }
    }
    for (const auto& k : rocks) {
        const double turn = dice.range(0, tau);
        const int hue = dice.pick(3);
        for (int i = 0; i < 4; ++i) {
            const double a = turn + i * 0.75 + dice.range(-0.2, 0.2);
            const double r = dice.range(0.40, 0.72), d = k.r + r * dice.range(0.45, 0.9);
            place(k.x + std::cos(a)*d, k.z + std::sin(a)*d, r, (hue + i % 2) % 3, false);
        }
    }
    for (int i = 0; i < 300; ++i) {
        const double a = i * 2.39996, c = std::cos(a), s = std::sin(a);
        const double drift = blur(c * 3.1 + 20, s * 3.1 + 20);
        const double d = dice.range(23.4, 30.5) + (drift < 0.4 ? 1.5 : 0);
        if (dice.next() > 0.25 + drift * 1.05) continue;
        const int hue = static_cast<int>(blur(c * 5 + 50, s * 5 + 9) * 2.99);
        const bool tall = d > 25.6 && dice.next() < 0.16;
        const double r = tall ? dice.range(0.62,0.95) : dice.range(0.55,1.15) + (d > 26 ? 0.25 : 0);
        place(c*d, s*d, r, dice.next() < 0.22 ? dice.pick(3) : hue, tall);
    }
}

// Reserve one contiguous prefix of vertices and indices for physics. This also
// keeps the static collision mesh free of the twig and foliage vertex streams.
void appendWood(MeshData& mesh, const Plant& plant, bool trunks) {
    const auto start = trunks ? 0 : plant.trunkVertices;
    const auto end = trunks ? plant.trunkVertices : plant.wood.size();
    const auto base = mesh.vertices.size();
    for (size_t i = start; i < end; ++i) {
        const auto& b = plant.wood[i];
        Vertex v{};
        v.position = plant.root + b.point;
        v.normal = b.normal;
        v.texCoord = {0, b.grain.w};
        v.color = vec4(vec3(b.grain), 0);
        v.boneWeights = vec4(plant.root, float(plant.bark));
        mesh.vertices.push_back(v);
    }
    const auto limit = trunks ? plant.trunkIndices : plant.indices.size();
    for (size_t i = trunks ? 0 : plant.trunkIndices; i < limit; ++i)
        mesh.indices.push_back(static_cast<uint32_t>(base + (plant.indices[i] - start)));
}

void expandBounds(ModelNode& bounds, vec3 p, float height, float width) {
    // Wind grows quadratically with height. The shadow pass enlarges each
    // card by 30%, so include its half-diagonal in every direction.
    const float padding = 0.005f * height * height + 0.55f + (1.30f / std::numbers::sqrt2_v<float>) * width;
    bounds.boundsMinimum = glm::min(bounds.boundsMinimum, p - padding);
    bounds.boundsMaximum = glm::max(bounds.boundsMaximum, p + padding);
}

void appendFoliage(MeshData& mesh, std::span<const Plant> plants, float widthScale = 1.0f) {
    // fieldBindings reads five consecutive vec4 attributes at locations 7..11
    // from each instance record. Only the four quad corners are vertex-rate.
    using Instance = std::array<vec4, 5>;
    static_assert(sizeof(Instance) == 80 && sizeof(Instance) <= sizeof(Vertex));
    static_assert(std::is_trivially_copyable_v<Vertex>);
    const size_t first = mesh.vertices.size();
    for (const auto& plant : plants) {
        for (const auto& spray : plant.foliage) {
            const Instance record{vec4(plant.root, plant.reach), spray.mass, spray.offset, spray.skin, spray.paint};
            auto& v = mesh.vertices.emplace_back();
            std::memcpy(&v, record.data(), sizeof(record));
            const vec3 p = vec3(spray.mass) + vec3(spray.offset);
            expandBounds(mesh.hierarchy, plant.root + p, p.y, spray.offset.w * widthScale);
        }
    }
    // Preserve the reference's independent draw order for each population.
    Dice dice{5};
    for (size_t i = mesh.vertices.size() - first; i > 1; --i) {
        const auto j = static_cast<size_t>(dice.next() * double(i));
        std::swap(mesh.vertices[first + i - 1], mesh.vertices[first + j]);
    }
}

void appendMaterials(MeshData& mesh, const std::filesystem::path& leafAtlas) {
    auto& bark = mesh.materials.emplace_back();
    bark.name = "Meadow / trunks and branches";
    bark.shaderConfiguration.shader(ShaderStage::Vertex) = "shader_meadow.vert";
    bark.shaderConfiguration.shader(ShaderStage::Fragment) = "shader_meadow.frag";
    auto& leaves = mesh.materials.emplace_back();
    leaves.name = "Meadow / tree and shrub foliage";
    leaves.doubleSided = true;
    leaves.texturePath = leafAtlas;
    leaves.alphaCutoff = 0.45f;
    leaves.shaderConfiguration.shader(ShaderStage::Vertex) = "field_foliage.vert";
    leaves.shaderConfiguration.shader(ShaderStage::Fragment) = "field_foliage.frag";
}

void appendQuad(MeshData& mesh) {
    const auto id = static_cast<uint32_t>(mesh.vertices.size());
    constexpr vec3 corners[]{{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
    for (const auto corner : corners) mesh.vertices.emplace_back().position = corner;
    mesh.indices.insert(mesh.indices.end(), {id, id+1, id+2, id, id+2, id+3});
}

void buildModel(Meadow::Model& model, std::span<const Plant> plants, size_t clearing,
                size_t treeCount, const std::filesystem::path& leafAtlas, float widthScale = 1.0f) {
    model.instances.emplace_back(1.0f);
    auto& mesh = model.mesh;
    size_t vertices = 4, indices = 6;
    for (const auto& plant : plants) {
        vertices += plant.wood.size() + plant.foliage.size();
        indices += plant.indices.size();
    }
    mesh.vertices.reserve(vertices);
    mesh.indices.reserve(indices);

    for (const auto& plant : plants) appendWood(mesh, plant, true);
    model.solidIndices = static_cast<uint32_t>(mesh.indices.size());
    for (const auto& plant : plants) appendWood(mesh, plant, false);
    appendMaterials(mesh, leafAtlas);
    mesh.parts.emplace_back().indexCount = static_cast<uint32_t>(mesh.indices.size());
    auto& bounds = mesh.hierarchy;
    bounds.hasBounds = true;
    bounds.boundsMinimum = vec3(std::numeric_limits<float>::max());
    bounds.boundsMaximum = -bounds.boundsMinimum;
    for (const auto& v : mesh.vertices)
        expandBounds(bounds, v.position, v.position.y - v.boneWeights.y, 0);

    auto& part = mesh.parts.emplace_back();
    part.materialIndex = 1;
    part.firstIndex = static_cast<uint32_t>(mesh.indices.size());
    part.indexCount = 6;
    appendQuad(mesh);
    part.instances.first = static_cast<uint32_t>(mesh.vertices.size());
    appendFoliage(mesh, plants.first(clearing), widthScale);
    appendFoliage(mesh, plants.subspan(clearing, treeCount - clearing));
    appendFoliage(mesh, plants.subspan(treeCount));
    part.instances.count = static_cast<uint32_t>(mesh.vertices.size()) - part.instances.first;
}

} // namespace

std::vector<Shrub> appendShrubPrototypes(MeshData& mesh, const Meadow& recipe) {
    std::vector<Plant> plants;
    shrubs(plants, recipe);
    const auto bark = static_cast<uint32_t>(mesh.materials.size());
    appendMaterials(mesh, recipe.directory / "leaves.png");
    const auto quad = static_cast<uint32_t>(mesh.indices.size());
    appendQuad(mesh);
    std::vector<Shrub> result;
    for (auto& plant : plants) {
        auto& shrub = result.emplace_back(Shrub{{plant.root.x, plant.root.z}, plant.reach, mesh.parts.size(), {}});
        plant.root = {};
        auto& leaves = mesh.parts.emplace_back();
        leaves.materialIndex = bark + 1;
        leaves.firstIndex = quad;
        leaves.indexCount = 6;
        leaves.instances.first = static_cast<uint32_t>(mesh.vertices.size());
        appendFoliage(mesh, std::span(&plant, 1));
        leaves.instances.count = static_cast<uint32_t>(plant.foliage.size());
        if (!plant.indices.empty()) {
            shrub.stems = mesh.parts.size();
            auto& wood = mesh.parts.emplace_back();
            wood.materialIndex = bark;
            wood.firstIndex = static_cast<uint32_t>(mesh.indices.size());
            appendWood(mesh, plant, false);
            wood.indexCount = static_cast<uint32_t>(plant.indices.size());
        }
    }
    return result;
}

MeshData treeMesh(const Meadow& recipe, size_t index) {
    if (index >= std::size(clearingTrees)) throw std::out_of_range("Unknown meadow tree");
    // Replay the clearing's random stream up to this tree so its branches,
    // occlusion and leaf colours match the original even when loaded alone.
    Dice dice{recipe.seed};
    Plant plant;
    for (size_t i = 0; i <= index; ++i) {
        const auto& t = clearingTrees[i];
        plant = grow(t.kind, t.size, t.turn, true, dice);
    }
    Meadow::Model model;
    // Frustum and shadow culling must include even the widest distant cards.
    buildModel(model, std::span(&plant, 1), 1, 1, recipe.directory / "leaves.png", 1.0f / std::sqrt(farSprayShare));
    return std::move(model.mesh);
}

void append(std::vector<Meadow::Model>& models, const Meadow& recipe,
            const std::filesystem::path& leafAtlas) {
    std::vector<Plant> plants;
    trees(plants, recipe);
    const size_t treeCount = plants.size();
    shrubs(plants, recipe);
    buildModel(models.emplace_back(), plants, std::size(clearingTrees), treeCount, leafAtlas);
}

} // namespace VulkCore::MeadowTrees
