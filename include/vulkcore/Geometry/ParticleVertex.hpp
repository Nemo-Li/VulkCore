#pragma once

#include <glm/glm.hpp>

namespace VulkCore {

// Particle vertices are already expanded to camera-facing quads on the CPU.
// Texture sampling is configured per Particle System GameObject; the vertex
// stays compact because all sprite appearance data is shared by its batch.
struct ParticleVertex {
    glm::vec3 position{0.0f};
    glm::vec2 texCoord{0.0f};
    glm::vec4 color{1.0f};
};

} // namespace VulkCore
