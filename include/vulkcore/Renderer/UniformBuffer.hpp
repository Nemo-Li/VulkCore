#pragma once

#include <array>

#include <glm/glm.hpp>

namespace VulkCore {

struct UniformBufferObject {
    glm::mat4 model{1.0f};
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    // Elapsed seconds, transition time, HDR exposure, and vegetation wind time.
    // All four values share a 16-byte std140 slot.
    glm::vec4 time{0.0f};
    glm::vec4 viewport{0.0f}; // width, height, 1/width, 1/height
    glm::vec4 ambientLight{0.18f, 0.21f, 0.24f, 1.0f}; // rgb color, intensity
    glm::vec4 sunLightDirection{0.45f, 0.55f, 0.75f, 1.0f}; // xyz direction, intensity
    glm::vec4 sunLightColor{0.82f, 0.86f, 0.9f, 1.0f}; // rgb color, reserved alpha
    // xyz is the camera position in normalized scene space; w is the scene
    // normalization scale used to convert terrain LOD distances to world units.
    glm::vec4 cameraPosition{0.0f};
    // xyz is the normalized player foot position. w is one while the player
    // is active, allowing vegetation shaders to disable interaction in editor
    // scenes without a separate descriptor layout.
    glm::vec4 playerPosition{0.0f};
    // xyz remains in terrain-world units because grass only needs its
    // direction and relative speed when choosing a trampling direction.
    glm::vec4 playerVelocity{0.0f};
    glm::vec4 distanceFogParams{0.0f}; // start, half distance, max opacity, enabled
    glm::vec4 distanceFogHorizon{0.0f}; // linear RGB
    glm::vec4 distanceFogUpper{0.0f}; // linear RGB
    glm::vec4 daylight{0.0f}; // daylight enabled, cloud time in seconds, cloud texture enabled, sky palette enabled
    static constexpr std::size_t kMaxFloatingMistPuffs = 16;
    glm::vec4 floatingMist{0.0f}; // count, opacity, time, reserved
    std::array<glm::vec4, kMaxFloatingMistPuffs> mistCenters{}; // world center, density
    std::array<glm::vec4, kMaxFloatingMistPuffs> mistInverseRadii{}; // xyz, noise seed
    // Reuse four reserved slots while preserving subsequent frame offsets.
    glm::vec4 environmentFogRanges{0.0f}; // start, end (zero when disabled), base height, top height
    glm::vec4 environmentFogColor{0.0f}; // linear RGB, distance opacity
    glm::vec4 environmentFogHeightColor{0.0f}; // linear RGB, height opacity
    // x: +1 wrapped meadow, 0 default, -1 meadow shading over tiled terrain.
    // Only the wrapped meadow uses yzw (height scale, soil bias, terrain radius).
    glm::vec4 terrainStyle{0.0f};
    bool paintedTerrain() const { return terrainStyle.x < -0.5f; }
    std::array<glm::vec4, 8> meadowCrowns{}; // world centre and radius, clearing-relative on the disc
    std::array<glm::vec4, 21> driftSurface{}; // XZ origin, inverse spacing and 9x9 ground heights
    std::array<glm::mat4, 3> sunShadowMatrices{}; // normalized scene to cascade clip space
    glm::vec4 sunShadowParams{0.0f}; // two view-depth splits, atlas tile size, enabled
    glm::vec4 sunShadowBias{0.0f}; // comparison bias in normalized light depth for each cascade
    glm::vec4 grassBladeWidthRange{0.0f}; // xy minimum and maximum base width in terrain units
    glm::vec4 effectLightCount{0.0f};
    std::array<glm::vec4, 8> effectLightPosition{}; // normalized position, cutoff radius
    std::array<glm::vec4, 8> effectLightColor{}; // linear radiance, decay
};

} // namespace VulkCore
