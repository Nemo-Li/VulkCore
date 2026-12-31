#include "vulkcore/Physics/PhysicsWorld.hpp"

#include "vulkcore/Terrain/Terrain.hpp"
#include "vulkcore/Renderer/Mesh.hpp"
#include <map>

#include <PxPhysicsAPI.h>
#include <cooking/PxCooking.h>
#include <foundation/PxMathUtils.h>
#include <extensions/PxDefaultCpuDispatcher.h>
#include <extensions/PxDefaultSimulationFilterShader.h>
#include <extensions/PxExtensionsAPI.h>
#include <extensions/PxRigidBodyExt.h>
#include <extensions/PxSimpleFactory.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace VulkCore {

namespace {

constexpr float kFixedTimeStep = 1.0f / 60.0f;
constexpr float kMaximumAccumulatedTime = 0.25f;
constexpr float kGravity = 18.0f;
constexpr float kGroundProbeDistance = 0.12f;
constexpr float kMinimumGroundNormalY = 0.35f;
constexpr float kMaximumGroundedUpwardSpeed = 1.0f;
constexpr float kPlayerMass = 70.0f;
constexpr float kPlayerFootStaticFriction = 1.35f;
constexpr float kPlayerFootDynamicFriction = 1.05f;
constexpr float kMinimumAnimatedFootContact = 0.2f;

physx::PxVec3 toPhysX(const glm::vec3& value) {
    return physx::PxVec3(value.x, value.y, value.z);
}

glm::vec3 fromPhysX(const physx::PxVec3& value) {
    return glm::vec3(value.x, value.y, value.z);
}

physx::PxCapsuleGeometry characterGeometry(float height, float radius) {
    if (!std::isfinite(height) || !std::isfinite(radius) || radius <= 0.0f || height < 2.0f * radius) {
        throw std::invalid_argument("invalid character capsule dimensions");
    }
    return physx::PxCapsuleGeometry(radius, height * 0.5f - radius);
}

physx::PxQuat uprightCapsuleRotation() {
    return physx::PxQuat(physx::PxHalfPi, physx::PxVec3(0.0f, 0.0f, 1.0f));
}

void configureCharacterShape(physx::PxShape& shape) {
    // PhysX capsules point along X. Keep the actor upright in Y-up world space.
    shape.setLocalPose(physx::PxTransform(uprightCapsuleRotation()));
    shape.setContactOffset(0.04f);
    shape.setFlag(physx::PxShapeFlag::eSCENE_QUERY_SHAPE, false);
}

// word1 is reserved for the player and its current pass-through target.
constexpr physx::PxU32 kPlayerFilter = 1;
constexpr physx::PxU32 kDashTargetFilter = 2;

physx::PxFilterFlags characterFilter(physx::PxFilterObjectAttributes a, physx::PxFilterData fa,
    physx::PxFilterObjectAttributes b, physx::PxFilterData fb, physx::PxPairFlags& flags,
    const void* data, physx::PxU32 size) {
    if ((fa.word1 == kPlayerFilter && fb.word1 == kDashTargetFilter) ||
        (fb.word1 == kPlayerFilter && fa.word1 == kDashTargetFilter)) {
        return physx::PxFilterFlag::eSUPPRESS;
    }
    return physx::PxDefaultSimulationFilterShader(a, fa, b, fb, flags, data, size);
}

void setDashTargetFilter(physx::PxRigidDynamic& actor, bool enabled) {
    physx::PxShape* shape = nullptr;
    actor.getShapes(&shape, 1);
    auto filter = shape->getSimulationFilterData();
    filter.word1 = enabled ? kDashTargetFilter : 0;
    shape->setSimulationFilterData(filter);
}

std::uint32_t workerThreadCount() {
    const std::uint32_t hardwareThreads = std::thread::hardware_concurrency();
    if (hardwareThreads <= 1) {
        return 1;
    }
    return std::clamp(hardwareThreads - 1u, 1u, 4u);
}

} // namespace

struct PhysicsWorld::Impl {
    struct GravityBox {
        physx::PxRigidDynamic* actor = nullptr;
        glm::vec3 halfExtents{0.0f};
        glm::vec3 previousCenter{0.0f};
        glm::vec3 currentCenter{0.0f};
        bool kinematic = false;
    };

    physx::PxDefaultAllocator allocator;
    physx::PxDefaultErrorCallback errorCallback;
    physx::PxFoundation* foundation = nullptr;
    physx::PxPhysics* physics = nullptr;
    physx::PxDefaultCpuDispatcher* dispatcher = nullptr;
    physx::PxScene* scene = nullptr;
    physx::PxMaterial* material = nullptr;
    physx::PxMaterial* rockMaterial = nullptr;
    physx::PxMaterial* playerFootMaterial = nullptr;
    struct Prop {
        physx::PxRigidStatic* actor;
        bool active;
    };
    std::map<std::array<float, 3>, Prop> props;
    std::vector<physx::PxRigidStatic*> sliceBases;
    struct LooseRock {
        physx::PxRigidDynamic* body;
        physx::PxVec3 origin;
        physx::PxTransform previous, current;
    };
    std::vector<LooseRock> looseRocks;
    std::unordered_map<std::size_t, physx::PxTriangleMesh*> prototypes;
    std::vector<physx::PxRigidStatic*> terrainActors;
    std::vector<physx::PxTriangleMesh*> terrainMeshes;
    struct StaticMesh {
        ColliderType type = ColliderType::None;
        physx::PxRigidStatic* actor = nullptr;
        glm::mat4 transform{1};
    };
    std::unordered_map<std::uint32_t, StaticMesh> staticMeshes;
    std::unordered_map<std::uint32_t, GravityBox> gravityBoxes;
    struct Character {
        physx::PxRigidDynamic* actor;
        physx::PxVec3 target;
        float height, radius;
        float dashLock = 0.0f;
        std::optional<float> previousAirborneY = std::nullopt;
    };
    std::unordered_map<std::uint32_t, Character> characters;
    physx::PxRigidDynamic* playerActor = nullptr;
    float playerHeight = 0.0f;
    float playerRadius = 0.0f;
    float accumulator = 0.0f;
    glm::vec3 previousPlayerFootPosition{0.0f};
    glm::vec3 currentPlayerFootPosition{0.0f};
    bool playerPoseInitialized = false;
    bool extensionsInitialized = false;
    bool grounded = false;
    glm::vec2 playerMovementDirection{0.0f};
    float playerTargetSpeed = 0.0f;
    std::optional<glm::vec2> playerMoveDestination;
    bool playerReachedDestination = false;
    float playerFootContactStrength = 1.0f;
    std::optional<physx::PxVec3> playerDebugVelocity;
    glm::vec2 playerDashVelocity{0.0f};
    float playerDashRemaining = 0.0f;
    std::optional<std::uint32_t> passThrough;

    struct AirStrike {
        std::uint32_t enemy;
        glm::vec3 origin, destination;
        float duration;
        float elapsed = 0;
    };
    std::optional<AirStrike> strike;

    void advanceAirStrike() {
        auto& action = *strike;
        auto& body = characters.at(action.enemy);
        action.elapsed += kFixedTimeStep;
        const float phase = action.elapsed / action.duration;
        // Drive dynamic bodies through the solver so terrain and other actors still block travel.
        const auto velocityTo = [](const glm::vec3& delta, float limit) {
            const float speed = glm::length(delta) / kFixedTimeStep;
            auto velocity = toPhysX(delta) / kFixedTimeStep;
            if (speed > limit) velocity *= limit / speed;
            velocity.y += kGravity * kFixedTimeStep;
            return velocity;
        };
        if (phase < 0.72f) {
            const float lift = 2.2f;
            const float error = body.target.y + lift - body.actor->getGlobalPose().p.y;
            body.actor->setLinearVelocity(velocityTo({0, error, 0}, 10.0f));
            auto goal = glm::mix(action.origin, action.destination, glm::smoothstep(0.025f, 0.19f, phase));
            goal.y += lift * glm::smoothstep(0.04f, 0.18f, phase);
            playerActor->setLinearVelocity(velocityTo(goal - rawPlayerFootPosition(), 90.0f));
        } else {
            // The finishing blow releases both bodies back to gravity and contact resolution.
            body.actor->setLinearVelocity({0, -17.0f, 0});
            playerActor->setLinearVelocity({0, -16.0f, 0});
            strike.reset();
        }
    }

    void finishDash() {
        playerDashRemaining = 0.0f;
        if (!passThrough) return;
        if (auto it = characters.find(*passThrough); it != characters.end()) {
            setDashTargetFilter(*it->second.actor, false);
        }
        passThrough.reset();
    }

    Impl() {
        try {
            foundation = PxCreateFoundation(
                PX_PHYSICS_VERSION,
                allocator,
                errorCallback
            );
            if (foundation == nullptr) {
                throw std::runtime_error("failed to create the PhysX foundation");
            }

            physics = PxCreatePhysics(
                PX_PHYSICS_VERSION,
                *foundation,
                physx::PxTolerancesScale()
            );
            if (physics == nullptr) {
                throw std::runtime_error("failed to create the PhysX SDK");
            }

            extensionsInitialized = PxInitExtensions(*physics, nullptr);
            if (!extensionsInitialized) {
                throw std::runtime_error("failed to initialize the PhysX extensions");
            }

            dispatcher = physx::PxDefaultCpuDispatcherCreate(workerThreadCount());
            if (dispatcher == nullptr) {
                throw std::runtime_error("failed to create the PhysX CPU dispatcher");
            }

            physx::PxSceneDesc sceneDescription(physics->getTolerancesScale());
            sceneDescription.gravity = physx::PxVec3(0.0f, -kGravity, 0.0f);
            sceneDescription.cpuDispatcher = dispatcher;
            sceneDescription.filterShader = characterFilter;
            sceneDescription.flags |= physx::PxSceneFlag::eENABLE_CCD;
            if (!sceneDescription.isValid()) {
                throw std::runtime_error("the PhysX scene description is invalid");
            }
            scene = physics->createScene(sceneDescription);
            if (scene == nullptr) {
                throw std::runtime_error("failed to create the PhysX scene");
            }

            material = physics->createMaterial(0.8f, 0.65f, 0.0f);
            if (material == nullptr) {
                throw std::runtime_error("failed to create the default PhysX material");
            }
            rockMaterial = physics->createMaterial(0.80f, 0.58f, 0.16f);
            if (!rockMaterial) throw std::runtime_error("failed to create the rock material");
            playerFootMaterial = physics->createMaterial(
                kPlayerFootStaticFriction,
                kPlayerFootDynamicFriction,
                0.0f
            );
            if (playerFootMaterial == nullptr) {
                throw std::runtime_error("failed to create the player foot material");
            }
            playerFootMaterial->setFrictionCombineMode(physx::PxCombineMode::eMAX);
        } catch (...) {
            shutdown();
            throw;
        }
    }

    ~Impl() {
        shutdown();
    }

    void shutdown() {
        clear();
        if (rockMaterial) {
            rockMaterial->release();
            rockMaterial = nullptr;
        }
        if (playerFootMaterial != nullptr) {
            playerFootMaterial->release();
            playerFootMaterial = nullptr;
        }
        if (material != nullptr) {
            material->release();
            material = nullptr;
        }
        if (scene != nullptr) {
            scene->release();
            scene = nullptr;
        }
        if (dispatcher != nullptr) {
            dispatcher->release();
            dispatcher = nullptr;
        }
        if (extensionsInitialized) {
            PxCloseExtensions();
            extensionsInitialized = false;
        }
        if (physics != nullptr) {
            physics->release();
            physics = nullptr;
        }
        if (foundation != nullptr) {
            foundation->release();
            foundation = nullptr;
        }
    }

    void removePlayer() {
        strike.reset();
        if (playerActor != nullptr) {
            playerActor->release();
            playerActor = nullptr;
        }
        playerHeight = 0.0f;
        playerRadius = 0.0f;
        grounded = false;
        previousPlayerFootPosition = glm::vec3(0.0f);
        currentPlayerFootPosition = glm::vec3(0.0f);
        playerPoseInitialized = false;
        playerMovementDirection = glm::vec2(0.0f);
        playerTargetSpeed = 0.0f;
        playerMoveDestination.reset();
        playerReachedDestination = false;
        playerFootContactStrength = 1.0f;
        playerDebugVelocity.reset();
        finishDash();
    }

    glm::vec3 rawPlayerFootPosition() const {
        if (playerActor == nullptr) {
            return glm::vec3(0.0f);
        }
        glm::vec3 position = fromPhysX(playerActor->getGlobalPose().p);
        position.y -= playerHeight * 0.5f;
        return position;
    }

    // Cook each indexed prototype once. The terrain and resident props share
    // the same triangle winding, double-sided queries and contact margin.
    physx::PxTriangleMesh* cook(std::span<const Vertex> source, std::span<const std::uint32_t> sourceIndices,
        std::size_t offset, std::size_t count, const glm::mat4* transform = nullptr) {
        if (offset > sourceIndices.size() || count > sourceIndices.size() - offset || !count || count % 3)
            throw std::invalid_argument("Invalid terrain prototype range");
        const auto rangeBegin = sourceIndices.begin() +
            static_cast<std::ptrdiff_t>(offset);
        const auto rangeEnd = rangeBegin + static_cast<std::ptrdiff_t>(count);
        const auto [minimumIndexIt, maximumIndexIt] =
            std::minmax_element(rangeBegin, rangeEnd);
        if (maximumIndexIt == rangeEnd || *maximumIndexIt >= source.size()) {
            throw std::invalid_argument("terrain collision index is out of bounds");
        }
        const std::uint32_t minimumIndex = *minimumIndexIt;
        const std::uint32_t maximumIndex = *maximumIndexIt;
        const std::size_t vertexCount =
            static_cast<std::size_t>(maximumIndex - minimumIndex) + 1;
        if (vertexCount > std::numeric_limits<physx::PxU32>::max() ||
            count / 3 > std::numeric_limits<physx::PxU32>::max()) {
            throw std::overflow_error(
                "terrain chunk collision mesh exceeds PhysX 32-bit limits"
            );
        }

        std::vector<physx::PxVec3> vertices;
        vertices.reserve(vertexCount);
        for (const auto& vertex : source.subspan(minimumIndex, vertexCount)) {
            vertices.push_back(toPhysX(transform ? glm::vec3(*transform * glm::vec4(vertex.position, 1)) : vertex.position));
        }
        std::vector<std::uint32_t> indices;
        indices.reserve(count);
        for (auto indexIt = rangeBegin; indexIt != rangeEnd; ++indexIt) {
            indices.push_back(*indexIt - minimumIndex);
        }

        physx::PxTriangleMeshDesc meshDescription;
        meshDescription.points.count = static_cast<physx::PxU32>(vertices.size());
        meshDescription.points.stride = sizeof(physx::PxVec3);
        meshDescription.points.data = vertices.data();
        meshDescription.triangles.count =
            static_cast<physx::PxU32>(indices.size() / 3);
        meshDescription.triangles.stride = 3 * sizeof(std::uint32_t);
        meshDescription.triangles.data = indices.data();
        if (!meshDescription.isValid()) {
            throw std::runtime_error(
                "rendered terrain chunk cannot be represented as a PhysX mesh"
            );
        }

        physx::PxCookingParams cookingParameters(
            physics->getTolerancesScale()
        );
        cookingParameters.suppressTriangleMeshRemapTable = true;
        cookingParameters.midphaseDesc = physx::PxMeshMidPhase::eBVH34;
        physx::PxTriangleMeshCookingResult::Enum cookingResult =
            physx::PxTriangleMeshCookingResult::eFAILURE;
        physx::PxTriangleMesh* collisionMesh = PxCreateTriangleMesh(
            cookingParameters,
            meshDescription,
            physics->getPhysicsInsertionCallback(),
            &cookingResult
        );
        if (collisionMesh == nullptr ||
            cookingResult == physx::PxTriangleMeshCookingResult::eFAILURE) {
            if (collisionMesh != nullptr) {
                collisionMesh->release();
            }
            throw std::runtime_error(
                "PhysX failed to cook a terrain chunk collision mesh"
            );
        }
        return collisionMesh;
    }

    physx::PxRigidStatic* addStatic(physx::PxTriangleMesh* collisionMesh,
        const physx::PxTransform& pose, const physx::PxMeshScale& scale) {
        physx::PxRigidStatic* collisionActor = physics->createRigidStatic(pose);
        if (collisionActor == nullptr) {
            throw std::runtime_error("PhysX failed to create a terrain chunk actor");
        }

        const physx::PxTriangleMeshGeometry terrainGeometry(
            collisionMesh,
            scale,
            physx::PxMeshGeometryFlag::eDOUBLE_SIDED
        );
        physx::PxShape* terrainShape = physics->createShape(
            terrainGeometry,
            *material,
            true
        );
        if (terrainShape == nullptr) {
            collisionActor->release();
            throw std::runtime_error(
                "PhysX failed to create a terrain chunk collision shape"
            );
        }
        terrainShape->setContactOffset(0.04f);
        collisionActor->attachShape(*terrainShape);
        terrainShape->release();
        scene->addActor(*collisionActor);
        return collisionActor;
    }

    void clearSliceBodies() {
        for (auto& rock : looseRocks) rock.body->release();
        looseRocks.clear();
        for (auto* actor : sliceBases) actor->release();
        sliceBases.clear();
    }

    void removeTerrain() {
        clearSliceBodies();
        for (auto& [key, entry] : props) entry.actor->release();
        props.clear();
        for (auto& [index, mesh] : prototypes) if (mesh) mesh->release();
        prototypes.clear();
        for (physx::PxRigidStatic* actor : terrainActors) {
            actor->release();
        }
        terrainActors.clear();
        for (physx::PxTriangleMesh* mesh : terrainMeshes) {
            mesh->release();
        }
        terrainMeshes.clear();
    }

    void clear() {
        removePlayer();
        for (auto& [id, mesh] : staticMeshes) if (mesh.actor) mesh.actor->release();
        staticMeshes.clear();
        for (const auto& entry : gravityBoxes) {
            entry.second.actor->release();
        }
        gravityBoxes.clear();
        for (auto& entry : characters) entry.second.actor->release();
        characters.clear();
        removeTerrain();
        accumulator = 0.0f;
    }

    void updateGroundedState() {
        grounded = false;
        if (scene == nullptr || playerActor == nullptr || playerHeight <= 0.0f) {
            return;
        }

        const physx::PxVec3 center = playerActor->getGlobalPose().p;
        if (playerActor->getLinearVelocity().y > kMaximumGroundedUpwardSpeed) {
            return;
        }
        const physx::PxQueryFilterData queryFilter(physx::PxQueryFlag::eSTATIC | physx::PxQueryFlag::eDYNAMIC);
        const float rayDistance = playerHeight * 0.5f + kGroundProbeDistance;
        const float offset = playerRadius * 0.7f;
        const std::array<physx::PxVec3, 5> probeOffsets{
            physx::PxVec3(0.0f, 0.0f, 0.0f),
            physx::PxVec3(offset, 0.0f, 0.0f),
            physx::PxVec3(-offset, 0.0f, 0.0f),
            physx::PxVec3(0.0f, 0.0f, offset),
            physx::PxVec3(0.0f, 0.0f, -offset)
        };
        for (const physx::PxVec3& probeOffset : probeOffsets) {
            physx::PxRaycastBuffer hit;
            const bool hasHit = scene->raycast(
                center + probeOffset,
                physx::PxVec3(0.0f, -1.0f, 0.0f),
                rayDistance,
                hit,
                physx::PxHitFlag::ePOSITION | physx::PxHitFlag::eNORMAL,
                queryFilter
            );
            if (hasHit && hit.hasBlock &&
                hit.block.normal.y >= kMinimumGroundNormalY) {
                grounded = true;
                return;
            }
        }
    }

    void applyPlayerDebugMovement(physx::PxVec3 desiredVelocity) {
        if (playerActor == nullptr) {
            return;
        }

        const physx::PxVec3 currentVelocity = playerActor->getLinearVelocity();
        if (desiredVelocity.y == 0.0f) {
            desiredVelocity.y = currentVelocity.y;
        }
        if (desiredVelocity != currentVelocity) {
            playerActor->setLinearVelocity(desiredVelocity, true);
        }
    }

    void applyPlayerFootTraction() {
        if (playerActor == nullptr || !grounded) {
            return;
        }

        const physx::PxVec3 currentVelocity = playerActor->getLinearVelocity();
        glm::vec2 desiredVelocity = playerMovementDirection * playerTargetSpeed;
        bool brakingForDestination = false;
        if (playerMoveDestination) {
            const glm::vec3 position = rawPlayerFootPosition();
            const glm::vec2 offset = *playerMoveDestination - glm::vec2(position.x, position.z);
            const float distance = glm::length(offset);
            if (distance <= PhysicsWorld::kPlayerArrivalRadius) {
                // Latch arrival before braking so contact corrections cannot restart the order.
                playerMoveDestination.reset();
                playerMovementDirection = glm::vec2(0.0f);
                playerTargetSpeed = 0.0f;
                playerReachedDestination = true;
                desiredVelocity = glm::vec2(0.0f);
            } else {
                const float approachSpeed = std::min(playerTargetSpeed,
                    distance * PhysicsWorld::kPlayerDestinationSlowdownRate);
                brakingForDestination = glm::length(glm::vec2(currentVelocity.x, currentVelocity.z)) > approachSpeed;
                desiredVelocity = offset * (approachSpeed / distance);
            }
        }
        const bool wantsMovement = playerTargetSpeed > 0.0f && !brakingForDestination;
        glm::vec2 velocityChange = desiredVelocity - glm::vec2(
            currentVelocity.x,
            currentVelocity.z
        );
        const float velocityChangeLength = glm::length(velocityChange);
        if (velocityChangeLength <= std::numeric_limits<float>::epsilon()) {
            return;
        }

        // Coulomb friction bounds the impulse available from a planted foot.
        // Stopping uses static friction to settle the body;
        // while running, the sampled animation contact controls how much of
        // the dynamic-friction budget the current stance can use.
        const float friction = wantsMovement
            ? kPlayerFootDynamicFriction
            : kPlayerFootStaticFriction;
        const float contactStrength = wantsMovement
            ? std::clamp(
                  playerFootContactStrength,
                  kMinimumAnimatedFootContact,
                  1.0f
              )
            : 1.0f;
        const float maximumVelocityChange =
            friction * kGravity * contactStrength * kFixedTimeStep;
        if (velocityChangeLength > maximumVelocityChange) {
            velocityChange *= maximumVelocityChange / velocityChangeLength;
        }
        playerActor->addForce(
            physx::PxVec3(velocityChange.x, 0.0f, velocityChange.y),
            physx::PxForceMode::eVELOCITY_CHANGE,
            true
        );
    }
};

PhysicsWorld::PhysicsWorld()
    : impl_(std::make_unique<Impl>()) {}

PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::clear() {
    impl_->clear();
}

void PhysicsWorld::setTerrain(const TerrainMeshData& mesh) {
    impl_->removeTerrain();
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        throw std::invalid_argument("terrain collision mesh cannot be empty");
    }
    if (mesh.indices.size() % 3 != 0) {
        throw std::invalid_argument("terrain collision indices must contain triangles");
    }
    if (mesh.vertices.size() > std::numeric_limits<physx::PxU32>::max() ||
        mesh.indices.size() / 3 > std::numeric_limits<physx::PxU32>::max()) {
        throw std::overflow_error("terrain collision mesh exceeds PhysX 32-bit limits");
    }

    struct IndexRange {
        std::size_t offset = 0;
        std::size_t count = 0;
    };
    std::vector<IndexRange> collisionRanges;
    collisionRanges.reserve(std::max<std::size_t>(mesh.chunks.size(), 1));
    for (const TerrainChunkMesh& chunk : mesh.chunks) {
        if (chunk.indexCount == 0) {
            continue;
        }
        if (chunk.indexOffset > mesh.indices.size() ||
            chunk.indexCount > mesh.indices.size() - chunk.indexOffset ||
            chunk.indexCount % 3 != 0) {
            throw std::invalid_argument("terrain chunk contains an invalid index range");
        }
        collisionRanges.push_back({chunk.indexOffset, chunk.indexCount});
    }
    if (collisionRanges.empty()) {
        collisionRanges.push_back({0, mesh.indices.size()});
    }
    impl_->terrainActors.reserve(collisionRanges.size());
    impl_->terrainMeshes.reserve(collisionRanges.size());

    try {
        for (const IndexRange& range : collisionRanges) {
            auto* collisionMesh = impl_->cook(mesh.vertices, mesh.indices, range.offset, range.count);
            impl_->terrainMeshes.push_back(collisionMesh);
            impl_->terrainActors.push_back(impl_->addStatic(collisionMesh,
                physx::PxTransform(physx::PxIdentity), physx::PxMeshScale()));
        }
    } catch (...) {
        impl_->removeTerrain();
        throw;
    }

    impl_->updateGroundedState();
}

void PhysicsWorld::clearSliceBodies() {
    impl_->clearSliceBodies();
}

void PhysicsWorld::removeStaticMesh(std::uint32_t id) {
    if (auto entry = impl_->staticMeshes.extract(id)) {
        if (entry.mapped().actor) entry.mapped().actor->release();
    }
}

void PhysicsWorld::updateStaticMesh(const MeshData& mesh, const ModelNode& node, const glm::mat4& transform,
                                    ColliderType type) {
    using namespace physx;
    auto& entry = impl_->staticMeshes[node.nodeId];
    if (entry.actor && entry.transform == transform && entry.type == type) return;
    const auto replace = [&](PxRigidStatic* actor) {
        if (!actor) throw std::runtime_error("Failed to create static collider");
        if (entry.actor) entry.actor->release();
        entry = {type, actor, transform};
    };
    if (type != ColliderType::TriangleMesh) {
        const auto x = toPhysX(transform[0]), y = toPhysX(transform[1]), z = toPhysX(transform[2]);
        const PxMat33 basis(x.getNormalized(), y.getNormalized(), z.getNormalized());
        const auto center = (node.boundsMinimum + node.boundsMaximum) * 0.5f;
        const auto half = glm::max(glm::vec3(0.01f), (node.boundsMaximum - node.boundsMinimum) *
            glm::vec3(x.magnitude(), y.magnitude(), z.magnitude()) * 0.5f);
        const PxTransform pose(toPhysX(transform * glm::vec4(center, 1)), PxQuat(basis).getNormalized());
        const auto attach = [&](const PxGeometry& geometry, const PxTransform& placement) {
            auto* actor = PxCreateStatic(*impl_->physics, placement, geometry, *impl_->material);
            replace(actor);
            impl_->scene->addActor(*actor);
        };
        if (type == ColliderType::Sphere)
            return attach(PxSphereGeometry(std::max({half.x, half.y, half.z})), pose);
        if (type == ColliderType::Capsule) {
            const float r = std::max(half.x, half.z);
            if (half.y <= r) return attach(PxSphereGeometry(r), pose);
            return attach(PxCapsuleGeometry(r, half.y - r), PxTransform(pose.p, pose.q * uprightCapsuleRotation()));
        }
        if (type == ColliderType::ConvexHull || type == ColliderType::Compound) {
            // Compound creates one convex actor per visible mesh node.
            std::vector<PxVec3> points;
            const auto gather = [&](auto& self, const ModelNode& partNode) -> void {
                if (!partNode.renderEnabled) return;
                for (auto index : partNode.meshPartIndices) {
                    const auto& part = mesh.parts.at(index);
                    for (std::size_t i = 0; i < part.indexCount; ++i) {
                        const auto& v = mesh.vertices.at(mesh.indices.at(part.firstIndex + i));
                        points.push_back(toPhysX(glm::mat3(transform) * (v.position - center)));
                    }
                }
                if (type == ColliderType::ConvexHull)
                    for (const auto& child : partNode.children) self(self, child);
            };
            gather(gather, node);
            PxConvexMeshDesc desc;
            desc.points.count = static_cast<PxU32>(points.size());
            desc.points.stride = sizeof(PxVec3);
            desc.points.data = points.data();
            desc.flags = PxConvexFlag::eCOMPUTE_CONVEX;
            const PxCookingParams params(impl_->physics->getTolerancesScale());
            if (points.size() >= 4) {
                if (auto* hull = PxCreateConvexMesh(params, desc, impl_->physics->getPhysicsInsertionCallback())) {
                    auto* actor = PxCreateStatic(*impl_->physics, PxTransform(pose.p), PxConvexMeshGeometry(hull), *impl_->material);
                    hull->release();
                    replace(actor);
                    impl_->scene->addActor(*actor);
                    return;
                }
            }
            // Flat or degenerate parts need a minimum thickness for solid contact.
        }
        return attach(PxBoxGeometry(toPhysX(half)), pose);
    }
    std::vector<std::uint32_t> indices;
    for (auto index : node.meshPartIndices) {
        const auto& part = mesh.parts.at(index);
        const std::size_t end = std::size_t(part.firstIndex) + part.indexCount;
        if (end > mesh.indices.size() || part.indexCount % 3) throw std::invalid_argument("Invalid static mesh range");
        // eDOUBLE_SIDED covers queries. Contacts must also work on the inside of a single shell.
        for (std::size_t i = part.firstIndex; i < end; i += 3) {
            const auto a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            indices.insert(indices.end(), {a, b, c, a, c, b});
        }
    }
    if (indices.empty()) return removeStaticMesh(node.nodeId);
    auto* shape = impl_->cook(mesh.vertices, indices, 0, indices.size(), &transform);
    physx::PxRigidStatic* actor;
    try {
        actor = impl_->addStatic(shape, physx::PxTransform(physx::PxIdentity), physx::PxMeshScale());
    } catch (...) {
        shape->release();
        throw;
    }
    shape->release();
    replace(actor);
}

namespace {
// PhysX capsules lie along local X. A sphere is a capsule with no cylindrical section.
void roundLines(const physx::PxTransform& pose, float radius, float half, std::vector<glm::vec3>& lines) {
    const auto point = [&](float x, float y, float z) {
        return fromPhysX(pose.transform(physx::PxVec3(x, y, z)));
    };
    constexpr int steps = 32;
    for (int i = 0; i < steps; ++i) {
        const float a = i * physx::PxTwoPi / steps, b = (i + 1) * physx::PxTwoPi / steps;
        const float u = radius * std::cos(a), v = radius * std::sin(a);
        const float s = radius * std::cos(b), t = radius * std::sin(b);
        lines.push_back(point(half, u, v));
        lines.push_back(point(half, s, t));
        if (half > 0) {
            lines.push_back(point(-half, u, v));
            lines.push_back(point(-half, s, t));
        }
        const float end = i < steps / 2 ? half : -half;
        lines.insert(lines.end(), {point(end + v, u, 0), point(end + t, s, 0),
                                   point(end + v, 0, u), point(end + t, 0, s)});
        if (half > 0 && i % (steps / 8) == 0) {
            lines.push_back(point(-half, u, v));
            lines.push_back(point(half, u, v));
        }
    }
}
} // namespace

void PhysicsWorld::appendCapsuleLines(glm::vec3 foot, float height, float radius, std::vector<glm::vec3>& lines) {
    foot.y += height * 0.5f;
    roundLines(physx::PxTransform(toPhysX(foot), uprightCapsuleRotation()), radius, height * 0.5f - radius, lines);
}

void PhysicsWorld::appendColliderLines(std::uint32_t id, std::vector<glm::vec3>& lines) const {
    using namespace physx;
    PxRigidActor* actor = nullptr;
    if (auto it = impl_->staticMeshes.find(id); it != impl_->staticMeshes.end()) actor = it->second.actor;
    if (auto it = impl_->gravityBoxes.find(id); it != impl_->gravityBoxes.end()) actor = it->second.actor;
    PxShape* shape = nullptr;
    if (!actor || !actor->getShapes(&shape, 1)) return;
    const auto pose = actor->getGlobalPose() * shape->getLocalPose();
    const auto& geometry = shape->getGeometry();
    if (geometry.getType() == PxGeometryType::eBOX) {
        const auto h = static_cast<const PxBoxGeometry&>(geometry).halfExtents;
        const auto corner = [&](int i) {
            return fromPhysX(pose.transform(PxVec3(i & 1 ? h.x : -h.x, i & 2 ? h.y : -h.y, i & 4 ? h.z : -h.z)));
        };
        for (int i = 0; i < 8; ++i) for (int bit : {1, 2, 4}) {
            if (!(i & bit)) lines.insert(lines.end(), {corner(i), corner(i | bit)});
        }
    } else if (geometry.getType() == PxGeometryType::eSPHERE) {
        roundLines(pose, static_cast<const PxSphereGeometry&>(geometry).radius, 0, lines);
    } else if (geometry.getType() == PxGeometryType::eCAPSULE) {
        const auto& capsule = static_cast<const PxCapsuleGeometry&>(geometry);
        roundLines(pose, capsule.radius, capsule.halfHeight, lines);
    } else if (geometry.getType() == PxGeometryType::eCONVEXMESH) {
        auto* mesh = static_cast<const PxConvexMeshGeometry&>(geometry).convexMesh;
        for (PxU32 i = 0; i < mesh->getNbPolygons(); ++i) {
            PxHullPolygon polygon;
            if (!mesh->getPolygonData(i, polygon)) continue;
            const auto* face = mesh->getIndexBuffer() + polygon.mIndexBase;
            for (int j = 0; j < polygon.mNbVerts; ++j) {
                const auto a = face[j], b = face[(j + 1) % polygon.mNbVerts];
                if (a >= b) continue;
                lines.push_back(fromPhysX(pose.transform(mesh->getVertices()[a])));
                lines.push_back(fromPhysX(pose.transform(mesh->getVertices()[b])));
            }
        }
    } else if (geometry.getType() == PxGeometryType::eTRIANGLEMESH) {
        auto* mesh = static_cast<const PxTriangleMeshGeometry&>(geometry).triangleMesh;
        const auto* data = mesh->getTriangles();
        const bool small = mesh->getTriangleMeshFlags().isSet(PxTriangleMeshFlag::e16_BIT_INDICES);
        const auto index = [&](PxU32 i) -> PxU32 {
            return small ? static_cast<const PxU16*>(data)[i] : static_cast<const PxU32*>(data)[i];
        };
        std::unordered_set<std::uint64_t> edges;
        for (PxU32 i = 0; i < mesh->getNbTriangles(); ++i) for (PxU32 j = 0; j < 3; ++j) {
            auto a = index(3 * i + j), b = index(3 * i + (j + 1) % 3);
            if (a > b) std::swap(a, b);
            if (!edges.insert((std::uint64_t(a) << 32) | b).second) continue;
            lines.push_back(fromPhysX(pose.transform(mesh->getVertices()[a])));
            lines.push_back(fromPhysX(pose.transform(mesh->getVertices()[b])));
        }
    }
}

void PhysicsWorld::addSliceBase(std::span<const Vertex> triangles) {
    impl_->sliceBases.reserve(impl_->sliceBases.size() + 1);
    std::vector<std::uint32_t> indices(triangles.size());
    for (std::size_t i = 0; i < indices.size(); ++i) indices[i] = static_cast<std::uint32_t>(i);
    auto* mesh = impl_->cook(triangles, indices, 0, indices.size());
    try {
        impl_->sliceBases.push_back(impl_->addStatic(mesh, physx::PxTransform(physx::PxIdentity), physx::PxMeshScale()));
    } catch (...) {
        mesh->release();
        throw;
    }
    mesh->release();
}

std::size_t PhysicsWorld::addSplitRock(std::span<const Vertex> lower, std::span<const Vertex> upper,
                                       glm::vec3 direction) {
    using namespace physx;
    direction.y = 0;
    if (upper.size() < 4 || upper.size() > std::numeric_limits<PxU32>::max() ||
        !toPhysX(direction).isFinite() || glm::dot(direction, direction) < 1.e-8f)
        throw std::invalid_argument("invalid severed rock");

    // Cook the actual cut shape around a nearby origin. World coordinates can be
    // hundreds of metres from zero and make thin sections lose precision.
    glm::vec3 lo = upper.front().position, hi = lo;
    for (const auto& v : upper) {
        lo = glm::min(lo, v.position);
        hi = glm::max(hi, v.position);
    }
    const auto origin = (lo + hi) * .5f;
    const PxVec3 forward = toPhysX(glm::normalize(direction));
    std::vector<PxVec3> points;
    points.reserve(upper.size());
    for (const auto& v : upper) points.push_back(toPhysX(v.position - origin));
    PxConvexMeshDesc desc;
    desc.points.count = static_cast<PxU32>(points.size());
    desc.points.stride = sizeof(PxVec3);
    desc.points.data = points.data();
    desc.flags = PxConvexFlag::eCOMPUTE_CONVEX;
    desc.vertexLimit = 128;
    const PxCookingParams params(impl_->physics->getTolerancesScale());
    auto* hull = PxCreateConvexMesh(params, desc, impl_->physics->getPhysicsInsertionCallback());
    if (!hull) throw std::runtime_error("cannot cook convex shape for severed rock");

    constexpr float density = 2450.f; // kg/m^3, mass and inertia follow the cut volume
    const PxTransform pose(toPhysX(origin));
    auto* body = PxCreateDynamic(*impl_->physics, pose, PxConvexMeshGeometry(hull), *impl_->rockMaterial, density);
    hull->release();
    if (!body) throw std::runtime_error("cannot create dynamic rock");
    body->setRigidBodyFlag(PxRigidBodyFlag::eENABLE_SPECULATIVE_CCD, true);
    body->setAngularDamping(.48f);
    body->setLinearDamping(.055f);
    body->setMaxAngularVelocity(11.f);
    body->setMaxDepenetrationVelocity(2.f);
    body->setSolverIterationCounts(8, 2);

    // Keep the original collider until both replacement shapes have succeeded.
    const auto id = impl_->looseRocks.size();
    try {
        impl_->looseRocks.reserve(id + 1);
        addSliceBase(lower);
    } catch (...) {
        body->release();
        throw;
    }
    impl_->scene->addActor(*body);
    impl_->looseRocks.push_back({body, pose.p, pose, pose});

    // One off-centre impulse from the incident side of the wave supplies both
    // lift and torque. Subsequent turns and the resting pose come from contact.
    const auto [nearPoint, farPoint] = std::minmax_element(points.begin(), points.end(), [&](PxVec3 a, PxVec3 b) {
        return a.dot(forward) < b.dot(forward);
    });
    const auto center = body->getCMassLocalPose().p;
    // A broad slab needs enough lift to rotate over its own leading edge.
    // Scale the wave's launch energy with that span, without prescribing where
    // the fragment lands. Keep the impulse close to the middle of the incident face.
    const float radius = .5f * (*farPoint - *nearPoint).dot(forward);
    const float speed = std::sqrt(kGravity * std::clamp(radius, .58f, 3.6f));
    const auto edge = *nearPoint - center;
    const auto axial = forward * edge.dot(forward);
    const auto lever = axial * .36f + PxVec3(edge.x - axial.x, 0, edge.z - axial.z) * .08f;
    const auto impulse = (forward * 1.28f + PxVec3(0, 1.32f, 0)) * (body->getMass() * speed);
    PxRigidBodyExt::addForceAtPos(*body, impulse, pose.p + center + lever, PxForceMode::eIMPULSE);
    return id;
}

std::optional<glm::mat4> PhysicsWorld::rockRenderTransform(std::size_t index) const {
    if (index >= impl_->looseRocks.size()) return std::nullopt;
    const auto& rock = impl_->looseRocks[index];
    const float t = std::clamp(impl_->accumulator / kFixedTimeStep, 0.f, 1.f);
    const auto p = rock.previous.p + (rock.current.p - rock.previous.p) * t;
    const auto q = physx::PxSlerp(t, rock.previous.q, rock.current.q).getNormalized();
    const physx::PxMat33 rotation(q);
    // The renderer retains the pre-cut world vertices for triplanar texturing.
    return glm::mat4(glm::vec4(fromPhysX(rotation.column0), 0), glm::vec4(fromPhysX(rotation.column1), 0),
                     glm::vec4(fromPhysX(rotation.column2), 0), glm::vec4(fromPhysX(p - q.rotate(rock.origin)), 1));
}

void PhysicsWorld::updateTerrainProps(const MeshData& mesh, std::span<const MeshPart> parts,
    std::span<const TerrainProp> instances) {
    // Keep actors on shared ground alive across cell boundaries, including
    // the one on which a character may be standing.
    for (auto& [key, entry] : impl_->props) entry.active = false;
    for (const auto& prop : instances) {
        if (prop.part >= parts.size()) throw std::invalid_argument("Invalid terrain prop prototype");
        const auto& t = prop.transform;
        const std::array key{t[3].x, t[3].y, t[3].z};
        if (const auto found = impl_->props.find(key); found != impl_->props.end()) {
            found->second.active = true;
            continue;
        }
        const auto& part = parts[prop.part];
        auto& prototype = impl_->prototypes[prop.part];
        if (!prototype) prototype = impl_->cook(mesh.vertices, mesh.indices, part.firstIndex, part.indexCount);
        const auto x = toPhysX(t[0]), y = toPhysX(t[1]), z = toPhysX(t[2]);
        const physx::PxMeshScale scale(physx::PxVec3(x.magnitude(), y.magnitude(), z.magnitude()));
        const physx::PxMat33 rotation(x.getNormalized(), y.getNormalized(), z.getNormalized());
        const physx::PxTransform pose(toPhysX(t[3]), physx::PxQuat(rotation).getNormalized());
        impl_->props.emplace(key, Impl::Prop{impl_->addStatic(prototype, pose, scale), true});
    }
    std::erase_if(impl_->props, [](const auto& pair) {
        if (pair.second.active) return false;
        pair.second.actor->release();
        return true;
    });
}

std::optional<glm::vec3> PhysicsWorld::raycastTerrain(
    const glm::vec3& origin, const glm::vec3& direction, float maxDistance
) const {
    const physx::PxQueryFilterData filter(physx::PxQueryFlag::eSTATIC);
    physx::PxRaycastBuffer hit;
    impl_->scene->raycast(toPhysX(origin), toPhysX(direction), maxDistance,
        hit, physx::PxHitFlag::ePOSITION, filter);
    return hit.hasBlock ? std::optional(fromPhysX(hit.block.position)) : std::nullopt;
}

float PhysicsWorld::terrainSweepDistance(
    const glm::vec3& origin,
    const glm::vec3& direction,
    float maxDistance,
    float radius
) const {
    // Terrain is static. Excluding dynamic bodies keeps the player capsule
    // from blocking a sweep that starts at the camera pivot inside it.
    const physx::PxQueryFilterData filter(physx::PxQueryFlag::eSTATIC);
    physx::PxSweepBuffer hit;
    impl_->scene->sweep(
        physx::PxSphereGeometry(radius),
        physx::PxTransform(toPhysX(origin)),
        toPhysX(direction),
        maxDistance,
        hit,
        physx::PxHitFlag::eDEFAULT,
        filter
    );
    return hit.hasBlock ? hit.block.distance : maxDistance;
}

void PhysicsWorld::placeGravityBox(
    std::uint32_t id, const glm::vec3& center, const glm::vec3& halfExtents, bool kinematic
) {
    const physx::PxTransform pose(toPhysX(center));
    const physx::PxBoxGeometry geometry(toPhysX(halfExtents));
    if (!pose.isValid() || !geometry.isValid()) {
        throw std::invalid_argument("invalid gravity box bounds");
    }

    auto& box = impl_->gravityBoxes[id];
    const bool newBox = box.actor == nullptr;
    if (newBox) {
        box.actor = physx::PxCreateDynamic(*impl_->physics, pose, geometry, *impl_->material, 50.0f);
        if (!box.actor) {
            impl_->gravityBoxes.erase(id);
            throw std::runtime_error("PhysX failed to create a model gravity body");
        }
        box.actor->setRigidDynamicLockFlags(
            physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_X |
            physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Y |
            physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Z
        );
        box.actor->setRigidBodyFlag(physx::PxRigidBodyFlag::eENABLE_SPECULATIVE_CCD, true);
        impl_->scene->addActor(*box.actor);
    } else {
        if (box.halfExtents != halfExtents) {
            physx::PxShape* shape = nullptr;
            box.actor->getShapes(&shape, 1);
            shape->setGeometry(geometry);
            physx::PxRigidBodyExt::updateMassAndInertia(*box.actor, 50.0f);
        }
        box.actor->setGlobalPose(pose);
    }
    if (box.kinematic != kinematic) {
        box.actor->setRigidBodyFlag(physx::PxRigidBodyFlag::eKINEMATIC, kinematic);
        box.kinematic = kinematic;
    }
    if (kinematic) {
        box.actor->setKinematicTarget(pose);
    } else if (!newBox) {
        box.actor->setLinearVelocity(physx::PxVec3(0.0f));
    }
    box.halfExtents = halfExtents;
    box.previousCenter = center;
    box.currentCenter = center;
}

void PhysicsWorld::removeGravityBox(std::uint32_t id) {
    const auto box = impl_->gravityBoxes.find(id);
    if (box != impl_->gravityBoxes.end()) {
        box->second.actor->release();
        impl_->gravityBoxes.erase(box);
    }
}

std::optional<glm::vec3> PhysicsWorld::gravityBoxRenderCenter(std::uint32_t id) const {
    const auto box = impl_->gravityBoxes.find(id);
    if (box == impl_->gravityBoxes.end()) return std::nullopt;
    const float interpolation = std::clamp(impl_->accumulator / kFixedTimeStep, 0.0f, 1.0f);
    return glm::mix(box->second.previousCenter, box->second.currentCenter, interpolation);
}

void PhysicsWorld::createPlayer(
    const glm::vec3& footPosition,
    float height,
    float radius,
    bool useStrongFriction
) {
    const auto playerGeometry = characterGeometry(height, radius);
    impl_->removePlayer();
    const glm::vec3 center = footPosition + glm::vec3(0.0f, height * 0.5f, 0.0f);
    impl_->playerActor = impl_->physics->createRigidDynamic(
        physx::PxTransform(toPhysX(center))
    );
    if (impl_->playerActor == nullptr) {
        throw std::runtime_error("PhysX failed to create the player actor");
    }

    // With position-based orders, cached friction anchors can pull the capsule
    // back after arrival, even though the current order is complete.
    impl_->playerFootMaterial->setFlag(physx::PxMaterialFlag::eDISABLE_STRONG_FRICTION, !useStrongFriction);
    physx::PxShape* playerShape = impl_->physics->createShape(
        playerGeometry,
        *impl_->playerFootMaterial,
        true
    );
    if (playerShape == nullptr) {
        impl_->removePlayer();
        throw std::runtime_error("PhysX failed to create the player collision shape");
    }
    configureCharacterShape(*playerShape);
    playerShape->setSimulationFilterData(physx::PxFilterData(0, kPlayerFilter, 0, 0));
    impl_->playerActor->attachShape(*playerShape);
    playerShape->release();

    impl_->playerActor->setMass(kPlayerMass);
    // Resolve opposing ground friction and character contacts during high-speed dashes.
    impl_->playerActor->setSolverIterationCounts(12, 4);
    impl_->playerActor->setLinearDamping(0.0f);
    impl_->playerActor->setAngularDamping(1.0f);
    impl_->playerActor->setRigidDynamicLockFlags(
        physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_X |
        physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Y |
        physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Z
    );
    impl_->playerActor->setRigidBodyFlag(
        physx::PxRigidBodyFlag::eENABLE_CCD,
        true
    );
    impl_->scene->addActor(*impl_->playerActor);
    impl_->playerHeight = height;
    impl_->playerRadius = radius;
    impl_->previousPlayerFootPosition = impl_->rawPlayerFootPosition();
    impl_->currentPlayerFootPosition = impl_->previousPlayerFootPosition;
    impl_->playerPoseInitialized = true;
    impl_->updateGroundedState();
}

bool PhysicsWorld::characterPathsCollide(const CapsuleMotion& a, const CapsuleMotion& b) {
    // Sweep in B's moving frame so even two fast patrols swapping sides are detected.
    const auto travel = (a.to - a.from) - (b.to - b.from);
    const auto delta = a.from - b.from;
    const float reach = a.radius + b.radius;
    if (std::abs(delta.x) > reach + std::abs(travel.x) ||
        std::abs(delta.z) > reach + std::abs(travel.z)) return false;

    // Allow touching characters to separate. The closest points on their upright
    // axis segments have zero vertical separation when their Y ranges overlap.
    const float gap = std::max(0.0f, delta.y + reach - b.height) -
                      std::max(0.0f, -delta.y + reach - a.height);
    if (glm::dot(glm::vec3(delta.x, gap, delta.z), travel) >= 0.0f) return false;

    const auto rotation = uprightCapsuleRotation();
    const auto center = delta + glm::vec3(0, (a.height - b.height) * 0.5f, 0);
    const float distance = glm::length(travel);
    physx::PxGeomSweepHit hit;
    return physx::PxGeometryQuery::sweep(toPhysX(travel / distance), distance,
        characterGeometry(a.height, a.radius), physx::PxTransform(toPhysX(center), rotation),
        characterGeometry(b.height, b.radius), physx::PxTransform(rotation), hit);
}

void PhysicsWorld::moveCharacterCapsule(
    std::uint32_t id, const glm::vec3& footPosition, float height, float radius
) {
    const auto geometry = characterGeometry(height, radius);
    const physx::PxTransform pose(toPhysX(footPosition + glm::vec3(0, height * 0.5f, 0)));
    if (!pose.isValid()) throw std::invalid_argument("invalid character position");
    if (auto it = impl_->characters.find(id); it != impl_->characters.end()) {
        auto& body = it->second;
        if (body.previousAirborneY) return;
        if (body.height != height || body.radius != radius) {
            physx::PxShape* shape = nullptr;
            body.actor->getShapes(&shape, 1);
            shape->setGeometry(geometry);
            body.height = height;
            body.radius = radius;
        }
        body.target = pose.p;
        return;
    }
    auto* actor = physx::PxCreateKinematic(*impl_->physics, pose, geometry, *impl_->material, 1.0f);
    if (!actor) throw std::runtime_error("PhysX failed to create character capsule");
    physx::PxShape* shape = nullptr;
    actor->getShapes(&shape, 1);
    configureCharacterShape(*shape);
    actor->setRigidBodyFlag(physx::PxRigidBodyFlag::eENABLE_SPECULATIVE_CCD, true);
    impl_->scene->addActor(*actor);
    impl_->characters.emplace(id, Impl::Character{actor, pose.p, height, radius});
}

bool PhysicsWorld::tryKnockUp(std::uint32_t id, const CapsuleMotion& sweep, float verticalSpeed) {
    const auto it = impl_->characters.find(id);
    if (it == impl_->characters.end() || it->second.previousAirborneY ||
        !std::isfinite(verticalSpeed) || verticalSpeed <= 0.0f) return false;
    auto& body = it->second;
    const auto rotation = uprightCapsuleRotation();
    const auto wind = characterGeometry(sweep.height, sweep.radius);
    const auto enemy = characterGeometry(body.height, body.radius);
    const physx::PxTransform start(toPhysX(sweep.from) + physx::PxVec3(0, sweep.height * 0.5f, 0), rotation);
    // The route target is the visible pose, submitted after the last fixed step.
    const physx::PxTransform target(body.target, rotation);
    const auto travel = toPhysX(sweep.to - sweep.from);
    const float distance = travel.magnitude();
    physx::PxGeomSweepHit hit;
    if (!physx::PxGeometryQuery::overlap(wind, start, enemy, target) &&
        (distance <= 1e-6f || !physx::PxGeometryQuery::sweep(travel / distance, distance,
            wind, start, enemy, target, hit))) return false;

    auto& actor = *body.actor;
    actor.setRigidBodyFlag(physx::PxRigidBodyFlag::eKINEMATIC, false);
    actor.setGlobalPose(physx::PxTransform(body.target));
    actor.setRigidDynamicLockFlags(physx::PxRigidDynamicLockFlag::eLOCK_LINEAR_X |
        physx::PxRigidDynamicLockFlag::eLOCK_LINEAR_Z | physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_X |
        physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Y | physx::PxRigidDynamicLockFlag::eLOCK_ANGULAR_Z);
    actor.setLinearVelocity(physx::PxVec3(0));
    actor.addForce(physx::PxVec3(0, actor.getMass() * verticalSpeed, 0), physx::PxForceMode::eIMPULSE);
    body.previousAirborneY = body.target.y;
    return true;
}

std::optional<float> PhysicsWorld::airborneFootHeight(std::uint32_t id) const {
    const auto it = impl_->characters.find(id);
    if (it == impl_->characters.end() || !it->second.previousAirborneY) return {};
    const auto& body = it->second;
    const float t = std::clamp(impl_->accumulator / kFixedTimeStep, 0.0f, 1.0f);
    return glm::mix(*body.previousAirborneY, body.actor->getGlobalPose().p.y, t) - body.height * 0.5f;
}

void PhysicsWorld::removeCharacterCapsule(std::uint32_t id) {
    if (auto it = impl_->characters.find(id); it != impl_->characters.end()) {
        if (impl_->strike && impl_->strike->enemy == id) {
            impl_->playerActor->setLinearVelocity(physx::PxVec3(0));
            impl_->strike.reset();
        }
        if (impl_->passThrough == id) impl_->passThrough.reset();
        it->second.actor->release();
        impl_->characters.erase(it);
    }
}

void PhysicsWorld::removePlayer() {
    impl_->removePlayer();
}

bool PhysicsWorld::hasPlayer() const {
    return impl_->playerActor != nullptr;
}

void PhysicsWorld::setPlayerFootTraction(
    const glm::vec2& direction,
    float targetSpeed,
    float contactStrength,
    std::optional<glm::vec2> destination
) {
    if (impl_->playerDebugVelocity && impl_->playerActor != nullptr) {
        // Clear debug horizontal momentum before returning to normal locomotion.
        const float verticalSpeed = impl_->playerActor->getLinearVelocity().y;
        impl_->playerActor->setLinearVelocity(physx::PxVec3(0.0f, verticalSpeed, 0.0f), true);
    }
    impl_->playerDebugVelocity.reset();
    impl_->playerMoveDestination.reset();
    impl_->playerReachedDestination = false;
    if (destination && std::isfinite(destination->x) && std::isfinite(destination->y)) {
        impl_->playerMoveDestination = destination;
    }
    const bool hasDirection = std::isfinite(direction.x) && std::isfinite(direction.y) &&
        glm::length(direction) > std::numeric_limits<float>::epsilon();
    if (!std::isfinite(targetSpeed) || targetSpeed <= 0.0f ||
        (!hasDirection && !impl_->playerMoveDestination)) {
        impl_->playerMoveDestination.reset();
        impl_->playerMovementDirection = glm::vec2(0.0f);
        impl_->playerTargetSpeed = 0.0f;
        impl_->playerFootContactStrength = 1.0f;
        return;
    }
    impl_->playerMovementDirection = hasDirection ? glm::normalize(direction) : glm::vec2(0.0f);
    impl_->playerTargetSpeed = targetSpeed;
    impl_->playerFootContactStrength = std::isfinite(contactStrength)
        ? std::clamp(contactStrength, 0.0f, 1.0f)
        : 1.0f;
}

void PhysicsWorld::setPlayerDebugMovement(const glm::vec2& horizontalVelocity, float ascentSpeed) {
    impl_->finishDash();
    impl_->playerDebugVelocity.emplace(
        std::isfinite(horizontalVelocity.x) ? horizontalVelocity.x : 0.0f,
        std::isfinite(ascentSpeed) ? std::max(0.0f, ascentSpeed) : 0.0f,
        std::isfinite(horizontalVelocity.y) ? horizontalVelocity.y : 0.0f
    );
}

bool PhysicsWorld::hitPlayerWithWeapon(glm::vec3 center, glm::vec2 facing) {
    if (!hasPlayer()) return false;
    const auto delta = playerFootPosition() + glm::vec3(0, 1, 0) - center;
    const glm::vec2 horizontal(delta.x, delta.z);
    if (glm::length(delta) > 2.3f || glm::dot(horizontal, facing) < 0.5f * glm::length(horizontal)) return false;
    impl_->playerActor->addForce({facing.x * 4, 2.2f, facing.y * 4}, physx::PxForceMode::eVELOCITY_CHANGE);
    return true;
}

bool PhysicsWorld::hitPlayerWithStone(glm::vec3 position, glm::vec2 direction) {
    if (!hasPlayer()) return false;
    auto nearest = playerFootPosition();
    nearest.y += glm::clamp(position.y - nearest.y, impl_->playerRadius, impl_->playerHeight - impl_->playerRadius);
    if (glm::distance(position, nearest) > impl_->playerRadius + 0.28f) return false;
    impl_->playerActor->addForce({direction.x * 3, 2.2f, direction.y * 3}, physx::PxForceMode::eVELOCITY_CHANGE);
    return true;
}

bool PhysicsWorld::startPlayerDash(const glm::vec2& horizontalVelocity, float duration) {
    if (!impl_->playerActor || !impl_->grounded || playerDashing() ||
        !std::isfinite(horizontalVelocity.x) || !std::isfinite(horizontalVelocity.y) ||
        !std::isfinite(duration) || duration <= 0.0f) {
        return false;
    }
    impl_->playerDebugVelocity.reset();
    impl_->playerDashVelocity = horizontalVelocity;
    impl_->playerDashRemaining = duration;
    return true;
}

std::optional<PhysicsWorld::CharacterTarget> PhysicsWorld::characterTarget(std::uint32_t id) const {
    const auto it = impl_->characters.find(id);
    if (it == impl_->characters.end()) return {};
    const auto& body = it->second;
    auto foot = fromPhysX(body.target) - glm::vec3(0, body.height * 0.5f, 0);
    if (body.previousAirborneY) foot.y = *airborneFootHeight(id);
    return CharacterTarget{foot, body.height, body.radius};
}

std::optional<float> PhysicsWorld::characterHitDistance(std::uint32_t id, const AimRay& aim) const {
    const auto target = characterTarget(id);
    if (!target) return {};
    const auto center = target->foot + glm::vec3(0, target->height * 0.5f, 0);
    physx::PxGeomRaycastHit hit;
    if (!physx::PxGeometryQuery::raycast(toPhysX(aim.origin), toPhysX(aim.direction),
            characterGeometry(target->height, target->radius),
            physx::PxTransform(toPhysX(center), uprightCapsuleRotation()), 1000.0f,
            physx::PxHitFlag::eDEFAULT, 1, &hit)) return {};
    if (hit.distance > 0 && raycastTerrain(aim.origin, aim.direction, hit.distance)) return {};
    return hit.distance;
}

std::optional<float> PhysicsWorld::dashTargetDistance(std::uint32_t id, const std::optional<AimRay>& aim) const {
    const auto it = impl_->characters.find(id);
    if (it == impl_->characters.end() || !impl_->playerActor || !impl_->grounded || playerDashing()) return {};
    const auto& target = it->second;
    if (target.dashLock > 0.0f) return {};
    const auto offset = fromPhysX(target.target) - playerFootPosition();
    const float distance = glm::length(glm::vec2(offset.x, offset.z));
    if (distance < 0.001f || distance > kDashTargetRange ||
        std::abs(offset.y - target.height * 0.5f) > 2.0f) return {};
    if (aim) return characterHitDistance(id, *aim);
    return distance;
}

std::optional<glm::vec2> PhysicsWorld::startDashThrough(std::uint32_t id, float duration) {
    const auto distance = dashTargetDistance(id, std::nullopt);
    if (!distance || duration <= 0.0f) return {};
    auto& target = impl_->characters.at(id);
    const auto offset = fromPhysX(target.target) - playerFootPosition();
    const auto direction = glm::vec2(offset.x, offset.z) / *distance;
    constexpr float minimumTravel = 5.0f;
    constexpr float clearancePastTarget = 2.25f;
    const float travel = std::max(minimumTravel,
        *distance + target.radius + impl_->playerRadius + clearancePastTarget);
    if (!startPlayerDash(direction * (travel / duration), duration)) return {};
    setDashTargetFilter(*target.actor, true);
    impl_->passThrough = id;
    target.dashLock = kDashTargetLockSeconds;
    return direction;
}

std::optional<glm::vec2> PhysicsWorld::startAirStrike(float animationDuration) {
    if (!hasPlayer() || playerDashing() || impl_->strike || !std::isfinite(animationDuration) ||
        animationDuration <= 0) return {};
    const auto origin = playerFootPosition();
    constexpr float range = 14.0f;
    float nearest = range;
    std::optional<std::uint32_t> selected;
    for (const auto& [id, body] : impl_->characters) {
        if (!body.previousAirborneY) continue;
        const auto foot = fromPhysX(body.target) - glm::vec3(0, body.height * 0.5f, 0);
        const float distance = glm::distance(foot, origin);
        if (distance > nearest || (distance == nearest && selected && id > *selected)) continue;
        nearest = distance;
        selected = id;
    }
    if (!selected) return {};
    const auto& body = impl_->characters.at(*selected);
    auto destination = fromPhysX(body.target) - glm::vec3(0, body.height * 0.5f, 0);
    const glm::vec2 offset(destination.x - origin.x, destination.z - origin.z);
    const auto facing = glm::length(offset) > 0.001f ? glm::normalize(offset) : glm::vec2(0, 1);
    destination -= glm::vec3(facing.x, 0, facing.y) * (body.radius + impl_->playerRadius + 0.32f);
    impl_->strike = Impl::AirStrike{*selected, origin, destination, animationDuration};
    return facing;
}

bool PhysicsWorld::airStrikeActive() const {
    return impl_->strike.has_value();
}

bool PhysicsWorld::playerDashing() const {
    return impl_->playerDashRemaining > 0.0f;
}

bool PhysicsWorld::jump(float verticalSpeed) {
    if (impl_->playerActor == nullptr || !impl_->grounded || playerDashing() || verticalSpeed <= 0.0f) {
        return false;
    }
    physx::PxVec3 linearVelocity = impl_->playerActor->getLinearVelocity();
    linearVelocity.y = verticalSpeed;
    impl_->playerActor->setLinearVelocity(linearVelocity, true);
    impl_->grounded = false;
    return true;
}

void PhysicsWorld::simulate(float deltaSeconds) {
    if (impl_->scene == nullptr) {
        return;
    }
    deltaSeconds = std::clamp(deltaSeconds, 0.0f, 0.1f);
    impl_->accumulator = std::min(
        impl_->accumulator + deltaSeconds,
        kMaximumAccumulatedTime
    );
    while (impl_->accumulator >= kFixedTimeStep) {
        const bool dashStep = playerDashing();
        if (impl_->strike) {
            impl_->advanceAirStrike();
        } else if (dashStep) {
            const glm::vec2 horizontal = impl_->playerDashVelocity *
                std::min(1.0f, impl_->playerDashRemaining / kFixedTimeStep);
            const float vertical = impl_->playerActor->getLinearVelocity().y;
            impl_->playerActor->setLinearVelocity({horizontal.x, vertical, horizontal.y}, true);
        } else if (impl_->playerDebugVelocity) {
            impl_->applyPlayerDebugMovement(*impl_->playerDebugVelocity);
        } else {
            impl_->applyPlayerFootTraction();
        }
        if (impl_->playerPoseInitialized) {
            impl_->previousPlayerFootPosition = impl_->currentPlayerFootPosition;
        }
        // Distribute patrol displacement over all substeps of a slow frame.
        const int steps = std::max(1, static_cast<int>(impl_->accumulator / kFixedTimeStep));
        for (auto& entry : impl_->characters) {
            auto& body = entry.second;
            body.dashLock = std::max(0.0f, body.dashLock - kFixedTimeStep);
            const auto current = body.actor->getGlobalPose().p;
            if (body.previousAirborneY) {
                body.previousAirborneY = current.y;
                continue;
            }
            if (current != body.target) {
                body.actor->setKinematicTarget(physx::PxTransform(current + (body.target - current) / float(steps)));
            }
        }
        impl_->scene->simulate(kFixedTimeStep);
        if (!impl_->scene->fetchResults(true)) {
            throw std::runtime_error("PhysX failed to fetch simulation results");
        }
        for (auto& [id, body] : impl_->characters) {
            if (!body.previousAirborneY || (impl_->strike && impl_->strike->enemy == id)) continue;
            auto& actor = *body.actor;
            const float y = actor.getGlobalPose().p.y;
            // Wait for the solver to stop the fall. The route also supplies a floor
            // for characters placed on a surface without a cooked terrain collider.
            if (y > body.target.y && (y > body.target.y + kGroundProbeDistance ||
                std::abs(actor.getLinearVelocity().y) > 0.1f)) continue;
            actor.setRigidDynamicLockFlags({});
            actor.setRigidBodyFlag(physx::PxRigidBodyFlag::eKINEMATIC, true);
            actor.setGlobalPose(physx::PxTransform(body.target));
            body.previousAirborneY.reset();
        }
        if (dashStep) {
            impl_->playerDashRemaining = std::max(0.0f, impl_->playerDashRemaining - kFixedTimeStep);
            if (impl_->playerDashRemaining <= 1e-6f) {
                impl_->finishDash();
                const float vertical = impl_->playerActor->getLinearVelocity().y;
                impl_->playerActor->setLinearVelocity({0.0f, vertical, 0.0f}, true);
            }
        }
        if (impl_->playerPoseInitialized) {
            impl_->currentPlayerFootPosition = impl_->rawPlayerFootPosition();
        }
        for (auto& entry : impl_->gravityBoxes) {
            auto& box = entry.second;
            box.previousCenter = box.currentCenter;
            box.currentCenter = fromPhysX(box.actor->getGlobalPose().p);
        }
        for (auto& rock : impl_->looseRocks) {
            rock.previous = rock.current;
            rock.current = rock.body->getGlobalPose();
        }
        impl_->updateGroundedState();
        impl_->accumulator -= kFixedTimeStep;
    }
    impl_->updateGroundedState();
}

glm::vec3 PhysicsWorld::playerFootPosition() const {
    return impl_->rawPlayerFootPosition();
}

glm::vec3 PhysicsWorld::playerRenderFootPosition() const {
    if (!impl_->playerPoseInitialized) {
        return impl_->rawPlayerFootPosition();
    }
    const float interpolation = std::clamp(
        impl_->accumulator / kFixedTimeStep,
        0.0f,
        1.0f
    );
    return glm::mix(
        impl_->previousPlayerFootPosition,
        impl_->currentPlayerFootPosition,
        interpolation
    );
}

glm::vec3 PhysicsWorld::playerLinearVelocity() const {
    return impl_->playerActor == nullptr
        ? glm::vec3(0.0f)
        : fromPhysX(impl_->playerActor->getLinearVelocity());
}

bool PhysicsWorld::playerGrounded() const {
    return impl_->grounded;
}

bool PhysicsWorld::playerReachedMoveDestination() const {
    return impl_->playerReachedDestination;
}

} // namespace VulkCore
