#pragma once

#include "vulkcore/Geometry/Vertex.hpp"
#include <span>
#include <vector>

namespace VulkCore {

// Non-indexed triangles in world metres. Call append once per material,
// then close all contours together so UV and material seams don't open holes.
struct PlaneSlice {
    struct Segment {
        glm::vec3 a, b;
    };
    glm::vec3 origin, normal;
    std::vector<Vertex> lower, upper;
    std::vector<Segment> edges;
    void append(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                const glm::mat4& transform);
    void cap();
};

} // namespace VulkCore
