#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include <glm/glm.hpp>

namespace VulkCore {

inline constexpr int kMaxPlacementBatchSize = 1024;
inline constexpr std::size_t kMaxPlacementBatches = 128;
inline constexpr std::size_t kMaxPlacedModels = 4096;
inline constexpr float kMaxPlacementRadius = 20000.0f;
inline constexpr float kMinPlacementScale = 0.01f;
inline constexpr float kMaxPlacementScale = 100.0f;

struct PlacementInstance {
    glm::vec3 position{0.0f};
    float yaw = 0.0f; // Radians about the vertical axis.
};

struct PlacementBatch {
    std::filesystem::path model;
    glm::vec2 center{0.0f}; // World X/Z.
    float radius = 25.0f;
    float scale = 1.0f;
    int count = 1;
    std::uint32_t seed = 1;
    std::vector<PlacementInstance> instances;
};

struct PlacementFootprint {
    glm::vec2 center;
    float radius;
};

bool placementFits(glm::vec2 center, float radius, std::span<const PlacementFootprint> occupied);
std::vector<PlacementInstance> scatterPlacement(const PlacementBatch& batch, float footprintRadius,
    std::span<const PlacementFootprint> occupied, const std::function<std::optional<float>(glm::vec2)>& groundHeight);

// Paths in YAML are relative to the layout file. Resolved positions and yaw are loaded verbatim.
std::vector<PlacementBatch> loadScenePlacements(const std::filesystem::path& path);
void saveScenePlacements(const std::filesystem::path& path, std::span<const PlacementBatch> batches);

} // namespace VulkCore
