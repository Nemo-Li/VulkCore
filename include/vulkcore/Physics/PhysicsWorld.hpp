#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include "vulkcore/Scene/SceneTypes.hpp"

#include <glm/glm.hpp>

namespace VulkCore {

struct TerrainMeshData;
struct MeshData;
struct MeshPart;
struct ModelNode;
struct TerrainProp;
struct Vertex;

// Owns the PhysX SDK objects used by the current scene. Rendering-facing
// headers never expose PhysX types, which keeps the dependency behind a small
// engine boundary and makes a future backend replacement possible.
class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Removes scene actors while retaining the initialized PhysX SDK.
    void clear();

    // Cooks each rendered terrain chunk into a static triangle-mesh collider.
    // Per-chunk AABBs and mesh BVHs keep broad/mid-phase rejection local.
    void setTerrain(const TerrainMeshData& mesh);
    void updateStaticMesh(const MeshData& mesh, const ModelNode& node, const glm::mat4& transform, ColliderType type);
    // World-space line pairs for the editor, taken from the cooked shape.
    void appendColliderLines(std::uint32_t id, std::vector<glm::vec3>& lines) const;
    static void appendCapsuleLines(glm::vec3 foot, float height, float radius, std::vector<glm::vec3>& lines);
    void removeStaticMesh(std::uint32_t id);
    // Static stumps and fully dynamic rock fragments live until a scene reset.
    void addSliceBase(std::span<const Vertex> triangles);
    std::size_t addSplitRock(std::span<const Vertex> lower, std::span<const Vertex> upper, glm::vec3 direction);
    std::optional<glm::mat4> rockRenderTransform(std::size_t index) const;
    void clearSliceBodies();
    void updateTerrainProps(const MeshData& mesh, std::span<const MeshPart> parts,
        std::span<const TerrainProp> instances);

    // Closest hit against the rendered terrain colliders along a unit direction.
    std::optional<glm::vec3> raycastTerrain(
        const glm::vec3& origin, const glm::vec3& direction, float maxDistance
    ) const;

    // Distance a sphere can travel along a unit direction before touching terrain.
    float terrainSweepDistance(
        const glm::vec3& origin,
        const glm::vec3& direction,
        float maxDistance,
        float radius
    ) const;

    // Imported models use upright box colliders. Repositioning resets their velocity.
    // Patrolling models can drive the collider pose from their route.
    void placeGravityBox(std::uint32_t id, const glm::vec3& center, const glm::vec3& halfExtents,
        bool kinematic = false);
    void removeGravityBox(std::uint32_t id);
    std::optional<glm::vec3> gravityBoxRenderCenter(std::uint32_t id) const;

    // Player positions use the bottom center of the upright capsule, matching
    // the renderer's existing player mesh coordinate convention.
    void createPlayer(const glm::vec3& footPosition, float height, float radius, bool useStrongFriction = true);
    struct CapsuleMotion {
        glm::vec3 from, to; // Foot positions in world space.
        float height, radius;
    };
    static bool characterPathsCollide(const CapsuleMotion& a, const CapsuleMotion& b);

    // Upright, animation-driven character. Height includes both hemispheres.
    void moveCharacterCapsule(std::uint32_t id, const glm::vec3& footPosition, float height, float radius);
    // A swept hit hands vertical motion to PhysX until the capsule lands.
    bool tryKnockUp(std::uint32_t id, const CapsuleMotion& sweep, float verticalSpeed);
    std::optional<float> airborneFootHeight(std::uint32_t id) const;
    void removeCharacterCapsule(std::uint32_t id);
    void removePlayer();
    bool hasPlayer() const;

    static constexpr float kPlayerArrivalRadius = 0.12f;
    static constexpr float kPlayerDestinationSlowdownRate = 4.0f;
    // Replaces debug movement with a friction-limited foot impulse request.
    // An optional X/Z destination is tracked at each fixed physics step.
    void setPlayerFootTraction(
        const glm::vec2& direction,
        float targetSpeed,
        float contactStrength,
        std::optional<glm::vec2> destination = std::nullopt
    );
    // Applies the requested horizontal velocity on the ground and in the air.
    // A zero ascent speed leaves vertical motion to gravity and collisions.
    void setPlayerDebugMovement(const glm::vec2& horizontalVelocity, float ascentSpeed);
    // Temporarily bypasses foot traction while retaining gravity, collisions and CCD.
    bool startPlayerDash(const glm::vec2& horizontalVelocity, float duration);
    struct AimRay {
        glm::vec3 origin, direction;
    };
    struct CharacterTarget {
        glm::vec3 foot;
        float height, radius;
    };
    std::optional<CharacterTarget> characterTarget(std::uint32_t id) const;
    // Picking a visible character is independent of E range and cooldown.
    std::optional<float> characterHitDistance(std::uint32_t id, const AimRay& aim) const;
    static constexpr float kDashTargetRange = 4.0f;
    static constexpr float kDashTargetLockSeconds = 6.0f;
    // With a ray, rank by the first visible capsule hit. Otherwise rank by player distance.
    std::optional<float> dashTargetDistance(std::uint32_t id, const std::optional<AimRay>& aim) const;
    std::optional<glm::vec2> startDashThrough(std::uint32_t id, float duration);
    bool playerDashing() const;
    bool hitPlayerWithWeapon(glm::vec3 center, glm::vec2 facing);
    bool hitPlayerWithStone(glm::vec3 position, glm::vec2 direction);
    // Returns the horizontal facing direction toward the selected airborne enemy.
    std::optional<glm::vec2> startAirStrike(float animationDuration);
    bool airStrikeActive() const;
    bool jump(float verticalSpeed);
    void simulate(float deltaSeconds);

    glm::vec3 playerFootPosition() const;
    // Smooth rendering pose interpolated between the two latest fixed steps.
    glm::vec3 playerRenderFootPosition() const;
    glm::vec3 playerLinearVelocity() const;
    bool playerGrounded() const;
    bool playerReachedMoveDestination() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace VulkCore
