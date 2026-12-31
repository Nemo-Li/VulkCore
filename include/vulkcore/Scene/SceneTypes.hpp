#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

#include <glm/glm.hpp>

namespace VulkCore {

struct SceneSettings;
struct SceneSnapshot;

// Model-space dimensions, anchored at the bottom center of the model bounds.
struct CharacterCapsule {
    float height = 1.8f;
    float radius = 0.32f;
};

enum class ColliderType { None, Box, Sphere, Capsule, ConvexHull, TriangleMesh, Compound, Character, GravityBox };

struct ColliderConfig {
    ColliderType type = ColliderType::None;
    CharacterCapsule capsule{};
};

struct EnemyPatrol {
    bool enabled = true;
    glm::vec2 offset{0.0f, -6.0f}; // X/Z metres from the authored position.
    float speed = 1.4f;
    float wait = 0.8f;
    float facingOffsetDegrees = 0.0f;
    bool plantsMushrooms = false;
    std::string walkClip, idleClip; // Empty selects an imported default.
};

struct ForestPatch {
    struct LodSplit {
        std::uint32_t lod0Count = 0;
        float splitDistance = 0.0f;
    };
    std::uint32_t seed = 0;
    std::uint32_t treeCount = 0;
    float nearDistance = 0.0f;
    float farDistance = 0.0f;
    std::optional<LodSplit> lodSplit;
};
struct ForestSpecies {
    std::filesystem::path model;
    std::string group;
    float minimumScale = 1.0f;
    float maximumScale = 1.0f;
    float weight = 1.0f;
};

struct PlayerSkillEffect {
    std::uint32_t nodeId = 0;
    float forwardOffset = 0.0f;
    float heightOffset = 0.0f;
    bool followPlayer = false;
    float travelSpeed = 0.0f;
    float travelDelay = 0.0f;
};

struct EffectCamera {
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    float fov = 43.0f;
    float aspect = 16.0f / 9.0f;
};

inline constexpr float kDefaultOchreDirtRatio = 0.80f;

} // namespace VulkCore
