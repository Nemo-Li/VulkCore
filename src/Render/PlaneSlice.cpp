#include "vulkcore/Geometry/PlaneSlice.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace VulkCore {
namespace {
using glm::vec3;
constexpr float epsilon = 0.0001f;

Vertex interpolate(const Vertex& a, const Vertex& b, float t) {
    Vertex v = a;
    v.position = glm::mix(a.position, b.position, t);
    v.normal = glm::mix(a.normal, b.normal, t);
    if (glm::dot(v.normal, v.normal) < 1.e-10f) v.normal = a.normal;
    v.texCoord = glm::mix(a.texCoord, b.texCoord, t);
    v.color = glm::mix(a.color, b.color, t);
    v.boneWeights = glm::mix(a.boneWeights, b.boneWeights, t);
    v.terrainMapping = glm::mix(a.terrainMapping, b.terrainMapping, t);
    return v;
}

void clip(const Vertex v[3], const float d[3], float sign, std::vector<Vertex>& out) {
    Vertex polygon[4];
    int count = 0;
    for (int i = 0; i < 3; ++i) {
        const int next = (i + 1) % 3;
        if (d[i] * sign >= 0) polygon[count++] = v[i];
        if (d[i] * d[next] < 0) {
            // Evaluate shared edges in the same order in both adjacent faces.
            const int a = d[i] < 0 ? i : next, b = d[i] < 0 ? next : i;
            polygon[count++] = interpolate(v[a], v[b], d[a] / (d[a] - d[b]));
        }
    }
    for (int i = 2; i < count; ++i) {
        out.insert(out.end(), {polygon[0], polygon[i - 1], polygon[i]});
    }
}
} // namespace

void PlaneSlice::append(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                        const glm::mat4& transform) {
    const auto normalMatrix = glm::transpose(glm::inverse(glm::mat3(transform)));
    for (std::size_t k = 0; k + 2 < indices.size(); k += 3) {
        Vertex v[3];
        float d[3];
        for (int i = 0; i < 3; ++i) {
            v[i] = vertices[indices[k + i]];
            v[i].position = transform * glm::vec4(v[i].position, 1);
            v[i].normal = normalMatrix * v[i].normal;
            const auto distance = glm::dot(normal, v[i].position - origin);
            d[i] = std::abs(distance) < epsilon ? 0 : distance;
        }
        const auto [lo, hi] = std::minmax({d[0], d[1], d[2]});
        if (hi <= 0 || lo > 0) {
            auto& dst = hi <= 0 ? lower : upper;
            dst.insert(dst.end(), v, v + 3);
            continue;
        }
        clip(v, d, 1, upper);
        clip(v, d, -1, lower);
        vec3 ends[2];
        int count = 0;
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3;
            if (d[i] == 0) ends[count++] = v[i].position;
            if (d[i] * d[j] < 0) {
                const int a = d[i] < 0 ? i : j, b = d[i] < 0 ? j : i;
                ends[count++] = glm::mix(v[a].position, v[b].position, d[a] / (d[a] - d[b]));
            }
        }
        if (count == 2) edges.push_back({ends[0], ends[1]});
    }
}

void PlaneSlice::cap() {
    // Weld duplicated seam vertices, then triangulate each connected section
    // independently. Never span the gap between separate trunks or branches.
    using Key = std::array<int, 3>;
    std::map<Key, unsigned> keys;
    std::vector<vec3> points;
    std::vector<std::vector<unsigned>> links;
    const auto point = [&](vec3 p) {
        const auto q = glm::ivec3(glm::round((p - origin) * 1000.f));
        auto [it, inserted] = keys.try_emplace({q.x, q.y, q.z}, static_cast<unsigned>(points.size()));
        if (inserted) {
            points.push_back(p);
            links.emplace_back();
        }
        return it->second;
    };
    for (const auto& [a, b] : edges) {
        const auto i = point(a), j = point(b);
        if (i != j) {
            links[i].push_back(j);
            links[j].push_back(i);
        }
    }
    const auto area = [&](vec3 a, vec3 b, vec3 c) { return glm::dot(glm::cross(b - a, c - a), normal); };
    std::vector<bool> used(points.size());
    for (unsigned i = 0; i < points.size(); ++i) {
        if (used[i]) continue;
        std::vector<vec3> loop;
        unsigned j = i;
        while (!used[j]) {
            used[j] = true;
            loop.push_back(points[j]);
            auto next = std::find_if(links[j].begin(), links[j].end(), [&](unsigned n) { return !used[n]; });
            if (next == links[j].end()) break;
            j = *next;
        }
        if (loop.size() < 3 || loop.size() > 1024 ||
            std::find(links[j].begin(), links[j].end(), i) == links[j].end())
            continue;
        float winding = 0;
        for (std::size_t k = 1; k + 1 < loop.size(); ++k)
            winding += area(loop[0], loop[k], loop[k + 1]);
        if (winding < 0) std::reverse(loop.begin(), loop.end());

        // Ear clipping also handles non-convex, simple sections.
        while (loop.size() >= 3) {
            const auto n = loop.size();
            for (std::size_t k = 0; k < n; ++k) {
                const auto a = loop[(k + n - 1) % n], b = loop[k], c = loop[(k + 1) % n];
                const float cross = area(a, b, c);
                if (cross < -1.e-7f) continue;
                if (cross > 1.e-7f) {
                    if (std::any_of(loop.begin(), loop.end(), [&](vec3 p) {
                            return p != a && p != b && p != c && area(a, b, p) >= -1.e-7f &&
                                   area(b, c, p) >= -1.e-7f && area(c, a, p) >= -1.e-7f;
                        }))
                        continue;
                    const glm::vec4 tint(0.59f, 0.32f, 0.13f, 1.f);
                    for (auto p : {a, b, c})
                        lower.push_back({p, normal, {p.x, p.z}, tint});
                    for (auto p : {a, c, b})
                        upper.push_back({p, -normal, {p.x, p.z}, tint});
                }
                loop.erase(loop.begin() + k);
                break;
            }
            if (n == loop.size()) break;
        }
    }
}

} // namespace VulkCore
