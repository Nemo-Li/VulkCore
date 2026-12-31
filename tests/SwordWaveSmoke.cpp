#include "vulkcore/Gameplay/SwordWave.hpp"
#include "vulkcore/Geometry/PlaneSlice.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <stdexcept>

using namespace VulkCore;
using glm::vec3;

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

float capArea(std::span<const Vertex> triangles, vec3 normal) {
    float area = 0;
    for (std::size_t i = 0; i < triangles.size(); i += 3) {
        const vec3 a = triangles[i].position;
        const vec3 b = triangles[i + 1].position;
        const vec3 c = triangles[i + 2].position;
        const float weight = glm::dot(glm::cross(b - a, c - a), normal);
        require(weight > 0, "inverted or degenerate cap triangle");
        area += .5f * weight;
    }
    return area;
}

void checkRockFall(PhysicsWorld& physics, const PlaneSlice& cut, float slope, int fps, float radius = 1.f) {
    const vec3 p = cut.origin, center = p + vec3(0, .5f, 0);
    const vec3 ground = p - vec3(0, 1, 0);
    const auto normal = glm::normalize(vec3(0, 1, -slope));
    const vec3 x(25, 0, 0), z(0, 25 * slope, 25);
    std::array<Vertex, 6> floor{};
    const vec3 corners[]{-x - z, -x + z, x + z, -x - z, x + z, x - z};
    for (int i = 0; i < 6; ++i)
        floor[i].position = ground + corners[i];
    physics.addSliceBase(floor);
    const auto id = physics.addSplitRock(cut.lower, cut.upper, {0, 0, -1});
    const auto pose = [&] { return physics.rockRenderTransform(id).value(); };
    const auto point = [&](vec3 v) { return vec3(pose() * glm::vec4(v, 1)); };
    require(glm::distance(point(center), center) < .001f, "rock jumped at the moment of cutting");
    float peak = center.y, spin = 0;
    for (int i = 0; i < fps * 6; ++i) {
        physics.simulate(1.f / fps);
        const vec3 position = point(center);
        peak = std::max(peak, position.y);
        spin = std::max(spin, 1.f - pose()[1].y);
        require(glm::dot(position - ground, normal) > 0, "rock fell through terrain");
    }
    require(peak > center.y + .12f && spin > .3f, "rock missing lift or angular impulse");
    const auto resting = pose();
    require(point(center).z < p.z - 1.5f * radius, "rock did not leave stump");
    float lowest = 100.f;
    for (const auto& v : cut.upper)
        lowest = std::min(lowest, glm::dot(point(v.position) - ground, normal));
    require(std::abs(lowest) < .035f, "rock did not settle on actual ground");
    for (int i = 0; i < fps; ++i)
        physics.simulate(1.f / fps);
    for (const auto& v : cut.upper)
        require(glm::distance(point(v.position), vec3(resting * glm::vec4(v.position, 1))) < .005f,
                "rock keeps drifting or spinning after settling");
    physics.clearSliceBodies();
    require(!physics.rockRenderTransform(id), "orphaned dynamic rock after scene reset");
}
} // namespace

int main() {
    const vec3 p(-180, 130, 420);
    const SwordSweep wave{p, p + vec3(0, 0, -10), {0, 0, -1}};
    vec3 impact;
    require(wave.crosses(p + vec3(0, 0, -7), .05f, .1f, impact), "large step skipped target");
    require(!wave.crosses(p + vec3(-4, .5f, -9), .05f, .1f, impact), "tip arrived before curve");
    require(wave.crosses(p + vec3(-4, .5f, -7), .05f, .1f, impact), "missed inclined tip");
    require(!wave.crosses(p + vec3(-5, .5f, -7), .05f, .1f, impact), "hit outside width");
    require(!wave.crosses(p + vec3(2, 2, -4), .2f, .3f, impact), "hit above blade");
    require(!wave.crosses(p + vec3(0, 0, 1), .05f, .1f, impact), "hit behind origin");
    const SwordSweep rotated{p, p + vec3(6, 0, 0), {1, 0, 0}};
    require(rotated.crosses(p + vec3(3, .5f, -4), .05f, .1f, impact), "world-space heading");

    std::array<Vertex, 8> cube{};
    for (unsigned i = 0; i < 8; ++i) {
        cube[i].position = vec3(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
        cube[i].normal = glm::normalize(cube[i].position);
    }
    const std::array<std::uint32_t, 36> indices{0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 4, 6, 0, 6, 2,
                                                1, 3, 7, 1, 7, 5, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3};
    const auto model = glm::translate(glm::mat4(1), p);
    PlaneSlice cut{p, wave.normal()};
    cut.append(cube, std::span(indices).first(18), model);
    cut.append(cube, std::span(indices).last(18), model);
    const auto lower = cut.lower.size(), upper = cut.upper.size();
    cut.cap();
    const float area = 4.f / cut.normal.y;
    require(std::abs(capArea(std::span(cut.lower).subspan(lower), cut.normal) - area) < .001f, "base not closed");
    require(std::abs(capArea(std::span(cut.upper).subspan(upper), -cut.normal) - area) < .001f, "top not closed");
    for (const auto& v : cut.upper)
        require(glm::dot(v.position - p, cut.normal) > -.0001f, "top crossed plane");
    for (const auto& v : cut.lower)
        require(glm::dot(v.position - p, cut.normal) < .0001f, "base crossed plane");
    PlaneSlice miss{p + vec3(0, 3, 0), wave.normal()};
    miss.append(cube, indices, model);
    require(miss.upper.empty() && miss.edges.empty() && miss.lower.size() == indices.size(), "false cut");

    PhysicsWorld physics;
    physics.addSliceBase(cut.lower);
    const auto down = vec3(0, -1, 0), above = p + vec3(.5f, 3, .2f);
    const auto base = physics.raycastTerrain(above, down, 5);
    require(base && std::abs(base->y - p.y + .5f * SwordSweep::slope) < .001f, "missing cut surface collision");
    require(!physics.raycastTerrain(p + vec3(0, .6f, 2), {0, 0, -1}, 4), "invisible top collision");
    physics.clearSliceBodies();
    require(!physics.raycastTerrain(above, down, 5), "base remained after reset");
    checkRockFall(physics, cut, 0.f, 60);
    checkRockFall(physics, cut, .12f, 30);
    checkRockFall(physics, cut, -.12f, 120);
    PlaneSlice slab{p, wave.normal()};
    slab.append(cube, indices, glm::scale(model, vec3(3.f, 1.f, 2.7f)));
    slab.cap();
    checkRockFall(physics, slab, 0.f, 60, 2.7f);
}
