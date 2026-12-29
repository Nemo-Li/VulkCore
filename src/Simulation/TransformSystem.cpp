#include "vulkcore/Simulation/SimulationWorld.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>

namespace VulkCore {

glm::mat4 nodeManualTransform(const ModelNode& node, const ModelNode& root,
    const glm::vec3& modelCenter, float modelScale) {
    if (!hasNodeTransformSettings(node)) {
        return glm::mat4(1.0f);
    }

    const float safeModelScale = std::max(modelScale, std::numeric_limits<float>::epsilon());
    const glm::mat4 rotation =
        glm::rotate(
            glm::mat4(1.0f),
            glm::radians(node.transformRotationDegrees.z),
            glm::vec3(0.0f, 0.0f, 1.0f)
        ) *
        glm::rotate(
            glm::mat4(1.0f),
            glm::radians(node.transformRotationDegrees.y),
            glm::vec3(0.0f, 1.0f, 0.0f)
        ) *
        glm::rotate(
            glm::mat4(1.0f),
            glm::radians(node.transformRotationDegrees.x),
            glm::vec3(1.0f, 0.0f, 0.0f)
        );
    const glm::mat4 localTransform =
        glm::translate(
            glm::mat4(1.0f),
            node.transformTranslation / safeModelScale
        ) *
        rotation *
        glm::scale(
            glm::mat4(1.0f),
            glm::vec3(std::max(node.transformScaleFactor, kMinimumModelScaleFactor))
        );

    // The imported geometry has already been flattened into model-root
    // coordinates. Conjugating the local transform keeps the selected node
    // as the pivot. The root uses the scene center to retain the previous
    // whole-model transform behavior.
    const glm::mat4 pivot = &node == &root
        ? glm::translate(glm::mat4(1.0f), modelCenter)
        : node.globalTransform;
    return pivot * localTransform * glm::inverse(pivot);
}

bool translateSceneNode(ModelNode& node, const glm::mat4& parentTransform, const glm::vec3& movement) {
    // Convert normalized scene displacement to the node's authored pivot axes.
    const glm::mat3 basis(parentTransform * node.globalTransform);
    if (glm::determinant(basis) == 0.0f) return false;
    const glm::vec3 position = node.transformTranslation + glm::inverse(basis) * movement;
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) return false;
    node.transformTranslation = position;
    return true;
}

namespace {
glm::mat4 nodeAnimationTransform(
    const ModelNode& node,
    float elapsedSeconds
) {
    if (!node.rotationAnimationEnabled) {
        return glm::mat4(1.0f);
    }

    const glm::vec3 rotationDegrees = node.rotationAnimationInitialDegrees +
        node.rotationAnimationSpeedDegrees * elapsedSeconds;
    const glm::mat4 rotation =
        glm::rotate(glm::mat4(1.0f), glm::radians(rotationDegrees.z), glm::vec3(0.0f, 0.0f, 1.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(rotationDegrees.y), glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::rotate(glm::mat4(1.0f), glm::radians(rotationDegrees.x), glm::vec3(1.0f, 0.0f, 0.0f));

    // The flattened vertex buffer is in model-root coordinates. Conjugating
    // the local rotation by the node's global transform makes the selected
    // node's own coordinate system the animation frame.
    return node.globalTransform * rotation * glm::inverse(node.globalTransform);
}

bool canThrowStone(const MeshData& mesh, std::uint32_t id) {
    for (const auto& instance : mesh.skeletalAnimationInstances) {
        if (instance.ownerNodeId == id && findAnimationClip(mesh, instance, "Catch_Stone") &&
            findAnimationClip(mesh, instance, "Attack_Throw")) return true;
    }
    return false;
}

void updateStoneAttack(PatrolState& state, const MeshData& mesh, std::uint32_t id,
    glm::vec3 center, bool airborne, const TransformInput& input) {
    state.cooldown = std::max(0.f, state.cooldown - input.deltaSeconds);
    if (!input.playerPosition || (airborne && (!state.attack || state.attack->time < StoneAttack::release))) {
        if (state.attack) state.cooldown = 1.f;
        state.attack.reset();
        return;
    }
    const auto target = *input.playerPosition + glm::vec3(0, 1, 0);
    const auto offset = target - center;
    const glm::vec2 direction(offset.x, offset.z);
    if (!state.attack) {
        if (state.cooldown > 0 || glm::length(offset) > 7.f || !canThrowStone(mesh, id)) return;
        state.attack.emplace();
        state.animationTime = 0;
    }
    auto& attack = *state.attack;
    if (attack.time < StoneAttack::release) {
        if (glm::length(direction) > 0.001f) attack.facing = glm::normalize(direction);
        attack.target = target;
    }
    attack.time += input.deltaSeconds;
    if (attack.time >= StoneAttack::duration) {
        state.attack.reset();
        state.cooldown = 2.f;
        state.animationTime = 0;
    }
}

void advanceStone(StoneAttack& attack, const glm::mat4& transform, const TransformInput& input) {
    if (attack.time < StoneAttack::release || attack.impactTime) return;
    if (attack.flight == 0) {
        // Weapon_L at frame 40 of Attack_Throw, even if the render skips the release frame.
        attack.origin = glm::vec3(transform * glm::vec4(0.18f, 2.02f, 2.04f, 1));
        attack.flight = glm::clamp(glm::distance(attack.origin, attack.target) / 11.f, 0.18f, 0.55f);
    }
    // Substep long frames so a fast stone cannot skip across the player capsule.
    const float elapsed = attack.time - StoneAttack::release;
    const float previous = std::max(0.f, elapsed - input.deltaSeconds);
    const int steps = std::max(1, static_cast<int>(std::ceil((elapsed - previous) * 60)));
    for (int i = 1; i <= steps; ++i) {
        const float t = glm::mix(previous, elapsed, float(i) / steps);
        attack.position = glm::mix(attack.origin, attack.target, t / attack.flight);
        attack.position.y += 4.905f * t * (attack.flight - t);
        const auto ground = input.groundHeight
            ? input.groundHeight({attack.position.x, attack.position.z}) : std::nullopt;
        if ((ground && attack.position.y <= *ground + 0.28f) ||
            (input.physics && input.physics->hitPlayerWithStone(attack.position, attack.facing))) {
            attack.impactTime = attack.time;
            break;
        }
    }
}

bool roam(SimulationWorld& world, PatrolState& state, const EnemyPatrol& config, bool airborne,
    const TransformInput& input) {
    if (!input.groundHeight || !input.playerSpawn) return false;
    const glm::vec2 spawn(input.playerSpawn->x, input.playerSpawn->z);
    const auto random = [&](float low, float high) {
        return std::uniform_real_distribution<float>(low, high)(world.patrolRandom);
    };
    const auto direction = [&] {
        const float angle = random(0.f, 6.2831853f);
        return glm::vec2(std::cos(angle), std::sin(angle));
    };
    if (!state.roamer) {
        for (int i = 0; i < 40; ++i) {
            const auto point = spawn + direction() * random(5.f, 14.f);
            const auto height = input.groundHeight(point);
            if (!height || std::abs(*height - input.playerSpawn->y) > 5.f) continue;
            const bool occupied = std::any_of(world.patrolStates.begin(), world.patrolStates.end(),
                [&](const auto& p) { return p.second.roamer && glm::distance(p.second.roamer->position, point) < 3.f; });
            if (occupied) continue;
            state.roamer = Roamer{point, direction(), 0, random(5.f, 25.f)};
            break;
        }
        if (!state.roamer) return false;
    }
    auto& route = *state.roamer;
    const float dt = input.deltaSeconds;
    state.walking = false;
    if (airborne) return true;
    if (state.waitRemaining > 0) {
        state.waitRemaining = std::max(0.f, state.waitRemaining - dt);
    } else {
        if (route.remaining <= 0) {
            // Bias distant wanderers toward spawn without imposing a patrol boundary.
            route.heading = direction();
            if (glm::distance(route.position, spawn) > 22 && random(0, 1) < 0.6f)
                route.heading = glm::normalize(spawn - route.position + route.heading * 12.f);
            route.remaining = random(4.f, 13.f);
        }
        const float step = std::min(config.speed * dt, route.remaining);
        const auto point = route.position + step * route.heading;
        const auto ground = input.groundHeight(point);
        if (ground && std::abs(*ground - input.groundHeight(route.position).value_or(*ground)) <= step + 0.05f) {
            route.position = point;
            route.remaining -= step;
            state.walking = step > 0;
        } else {
            route.remaining = 0;
        }
        if (route.remaining <= 0) state.waitRemaining = random(0, config.wait);
    }
    return true;
}

bool updateEnemyPatrol(SimulationWorld& world, const MeshData& mesh, const EnemyPatrol& config, PatrolState& state, const ModelNode& node,
    glm::mat4& transform, bool visible, bool airborne, const TransformInput& input
) {
    const float deltaSeconds = input.deltaSeconds;
    const float routeLength = glm::length(config.offset);
    if (!config.enabled || !visible || input.editing || (!config.plantsMushrooms && routeLength < 0.01f)) {
        state = {};
        return false;
    }

    const glm::vec3 center(transform * glm::vec4((node.boundsMinimum + node.boundsMaximum) * 0.5f, 1.0f));
    const glm::vec2 start(center.x, center.z);
    glm::vec2 direction = config.plantsMushrooms ? glm::vec2(0, 1) : config.offset / routeLength;
    const bool wasWalking = state.walking;
    const bool wasReturning = state.returning;
    if (config.plantsMushrooms) {
        if (!roam(world, state, config, airborne, input)) return false;
        direction = state.roamer->heading;
    } else {
        state.walking = false;
        const auto current = start + direction * state.distance;
        glm::vec3 currentCenter(current.x, center.y, current.y);
        if (input.groundHeight && input.playerPosition) {
            if (auto ground = input.groundHeight(current)) currentCenter.y = *ground + 1.f;
        }
        updateStoneAttack(state, mesh, node.nodeId, currentCenter, airborne, input);
        const bool paused = airborne || state.attack.has_value();
        if (!paused && state.waitRemaining > 0.0f) {
            state.waitRemaining = std::max(0.0f, state.waitRemaining - deltaSeconds);
        } else if (!paused) {
            const float end = state.returning ? 0.0f : routeLength;
            const float stride = config.speed * deltaSeconds;
            const float next = state.returning ? std::max(end, state.distance - stride)
                : std::min(end, state.distance + stride);
            const bool wantsToMove = next != state.distance;
            if (wantsToMove && (!input.groundHeight || input.groundHeight(start + direction * next))) {
                state.walking = true;
                state.distance = next;
            }
            if (state.distance == end || (wantsToMove && !state.walking)) {
                state.returning = !state.returning;
                state.waitRemaining = config.wait;
            }
        }
    }
    if (state.walking != wasWalking) state.animationTime = 0.0f;
    state.animationTime += deltaSeconds;

    const glm::vec2 position = state.roamer ? state.roamer->position : start + direction * state.distance;
    glm::vec3 patrolCenter(position.x, center.y, position.y);
    if (input.groundHeight) {
        const auto ground = input.groundHeight(position);
        if (!ground) {
            state.walking = false;
            return false;
        }
        const glm::vec3 halfSize = (node.boundsMaximum - node.boundsMinimum) * 0.5f;
        const glm::vec3 verticalAxis(transform[0].y, transform[1].y, transform[2].y);
        patrolCenter.y = *ground + glm::dot(glm::abs(verticalAxis), halfSize);
    }
    // Finish the current stride facing the endpoint, then turn as the next leg starts.
    const bool facingReturn = !state.walking && state.waitRemaining > 0.0f ? !state.returning : wasReturning;
    const glm::vec2 facing = facingReturn ? -direction : direction;
    float yaw = std::atan2(facing.x, facing.y) + glm::radians(config.facingOffsetDegrees);
    if (state.attack) {
        const auto aim = state.attack->facing;
        yaw = std::atan2(aim.x, aim.y) - std::atan2(transform[2].x, transform[2].z);
    }
    transform = glm::translate(glm::mat4(1.0f), patrolCenter) *
        glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0.0f, 1.0f, 0.0f)) *
        glm::translate(glm::mat4(1.0f), -center) * transform;
    if (state.attack) advanceStone(*state.attack, transform, input);
    return true;
}

struct PatrolMotion {
    const ModelNode& node;
    PhysicsWorld::CapsuleMotion path;
    PatrolState before;
    glm::vec3 correction{0.0f};
    bool reverse = false;
};

// Kinematic actors cannot push each other. Resolve all intended steps before
// submitting targets, including chains where a stopped actor blocks a follower.
void resolvePatrolContacts(std::vector<PatrolMotion>& motions) {
    const auto stop = [](PatrolMotion& motion, bool reverse) {
        motion.correction = motion.path.from - motion.path.to;
        motion.path.to = motion.path.from;
        motion.reverse = reverse;
    };
    bool changed;
    do {
        changed = false;
        for (std::size_t i = 0; i < motions.size(); ++i) {
            for (std::size_t j = i + 1; j < motions.size(); ++j) {
                auto& a = motions[i];
                auto& b = motions[j];
                if (!PhysicsWorld::characterPathsCollide(a.path, b.path)) continue;
                const bool movingA = a.path.from != a.path.to;
                const bool movingB = b.path.from != b.path.to;
                if (movingA && movingB) {
                    auto stillA = a.path, stillB = b.path;
                    stillA.to = stillA.from;
                    stillB.to = stillB.from;
                    const bool passA = !PhysicsWorld::characterPathsCollide(a.path, stillB);
                    const bool passB = !PhysicsWorld::characterPathsCollide(stillA, b.path);
                    if (passA || passB) {
                        const bool first = passA && (!passB || a.node.nodeId < b.node.nodeId);
                        stop(first ? b : a, false);
                        changed = true;
                        continue;
                    }
                }
                if (movingA) stop(a, true);
                if (movingB) stop(b, true);
                changed = true;
            }
        }
    } while (changed);
}

void updateModelGravity(
    const TransformInput& input, const ModelNode& root, std::optional<glm::mat4>& lastTransform,
    ModelNode& node, const glm::mat4& parentTransform, glm::mat4& transform, bool visible, bool patrolControlled
) {
    if (!visible) {
        input.physics->removeGravityBox(node.nodeId);
        lastTransform.reset();
        return;
    }

    const glm::vec3 center(transform * glm::vec4((node.boundsMinimum + node.boundsMaximum) * 0.5f, 1.0f));
    if (patrolControlled || !lastTransform || *lastTransform != transform) {
        const glm::vec3 halfSize = (node.boundsMaximum - node.boundsMinimum) * 0.5f;
        const glm::vec3 halfExtents = glm::max(glm::vec3(0.02f),
            glm::abs(glm::vec3(transform[0])) * halfSize.x +
            glm::abs(glm::vec3(transform[1])) * halfSize.y +
            glm::abs(glm::vec3(transform[2])) * halfSize.z);
        glm::vec3 bodyCenter = center;
        // An editor move or resize can place the box under a rising terrain surface.
        if (const auto ground = input.groundHeight({center.x, center.z});
            ground && center.y - halfExtents.y < *ground - 0.03f) {
            bodyCenter.y = *ground + halfExtents.y + 0.02f;
        }
        input.physics->placeGravityBox(node.nodeId, bodyCenter, halfExtents, patrolControlled);
    }
    if (patrolControlled) {
        // Restore the editable pose and a dynamic collider when play is paused.
        lastTransform.reset();
        return;
    }
    if (const auto position = input.physics->gravityBoxRenderCenter(node.nodeId);
        position && *position != center &&
        translateSceneNode(node, parentTransform, (*position - center) * input.modelScale)) {
        transform = parentTransform * nodeManualTransform(node, root, input.modelCenter, input.modelScale);
    }
    lastTransform = transform;
}

} // namespace

void SimulationWorld::updateMushrooms(const TransformInput& input) {
    if (input.editing || !input.playerPosition) {
        mushrooms.clear();
        previousFoot.reset();
        slowSeconds = 0;
        return;
    }
    const float dt = input.deltaSeconds;
    slowSeconds = std::max(0.f, slowSeconds - dt);
    const auto foot = *input.playerPosition;
    // Sweep the feet so a fast dash cannot skip over a trap. Ignore teleports.
    auto start = previousFoot.value_or(foot);
    if (glm::distance(start, foot) > 4.f) start = foot;
    previousFoot = foot;
    const auto delta = foot - start;
    const glm::vec2 travel(delta.x, delta.z);
    for (auto& trap : mushrooms) {
        trap.age += dt;
        if (trap.blastAge) {
            *trap.blastAge += dt;
            continue;
        }
        const glm::vec2 offset(trap.foot.x - start.x, trap.foot.z - start.z);
        const float t = glm::clamp(glm::dot(offset, travel) / std::max(1e-6f, glm::dot(travel, travel)), 0.f, 1.f);
        if (glm::length(offset - travel * t) <= 0.65f &&
            std::abs(start.y + t * delta.y - trap.foot.y) <= 0.48f) {
            trap.blastAge = 0.f;
            slowSeconds = 3.f;
        }
    }
    std::erase_if(mushrooms, [](const Mushroom& trap) {
        return trap.blastAge ? *trap.blastAge >= 0.65f : trap.age >= 600.f;
    });
}

bool SimulationWorld::updateTransforms(SceneDocument& document, const TransformInput& input) {
    updateMushrooms(input);
    bool edited = false;
    const auto& root = document.mesh.hierarchy;
    transforms.clear();
    visibility.clear();
    std::vector<PatrolMotion> motions;
    motions.reserve(document.characterCapsules.size());

    const auto updateNode = [&](
                                const auto& self,
                                ModelNode& node,
                                const glm::mat4& parentTransform,
                                bool parentRenderEnabled
                            ) -> void {
        glm::mat4 objectTransform = parentTransform;
        if (node.objectType == SceneObjectType::Player) {
            objectTransform *= input.playerTransform;
        }
        if (input.editMovement != glm::vec3(0.0f) && input.selected == document.reference(node.nodeId)) {
            edited |= translateSceneNode(node, objectTransform, input.editMovement);
        }
        const bool isPreview = node.nodeId == input.previewNode;
        const bool renderEnabled = parentRenderEnabled && node.renderEnabled &&
            !document.removed.contains(node.nodeId);
        glm::mat4 transform = isPreview
            ? input.previewTransform
            : objectTransform * nodeManualTransform(node, root, input.modelCenter, input.modelScale);
        const auto patrol = document.patrols.find(node.nodeId);
        const auto before = patrol != document.patrols.end() ? patrolStates[node.nodeId] : PatrolState{};
        const auto airborneY = input.physics && patrol != document.patrols.end() && !input.editing && !isPreview
            ? input.physics->airborneFootHeight(node.nodeId) : std::nullopt;
        const bool patrolControlled = patrol != document.patrols.end() &&
            updateEnemyPatrol(*this, document.mesh, patrol->second, patrolStates[node.nodeId], node, transform,
                renderEnabled, airborneY.has_value(), input);
        if (input.physics) {
            const auto capsule = document.characterCapsules.find(node.nodeId);
            if (capsule != document.characterCapsules.end()) {
                // A character owns one collider, even if an imported prop also has gravity enabled.
                if (!renderEnabled || input.editing || isPreview || !node.hasBounds) {
                    input.physics->removeCharacterCapsule(node.nodeId);
                } else {
                    const auto half = (node.boundsMaximum - node.boundsMinimum) * 0.5f;
                    glm::vec3 foot(transform * glm::vec4(node.boundsMinimum + half, 1.0f));
                    const glm::vec3 vertical(transform[0].y, transform[1].y, transform[2].y);
                    foot.y -= glm::dot(glm::abs(vertical), half);
                    const float scale = glm::length(glm::vec3(transform[1]));
                    if (airborneY) {
                        // The dynamic capsule follows the airborne mesh. Reserve its landing
                        // spot in the patrol planner so another patrol cannot stop underneath.
                        transform[3].y += *airborneY - foot.y;
                    }
                    auto previous = foot;
                    if (patrolControlled && patrol->second.plantsMushrooms) {
                        if (before.roamer) {
                            previous.x = before.roamer->position.x;
                            previous.z = before.roamer->position.y;
                            previous.y = input.groundHeight(before.roamer->position).value_or(foot.y);
                        }
                    } else if (patrolControlled && patrolStates.at(node.nodeId).walking) {
                        const auto direction = glm::normalize(patrol->second.offset);
                        const auto step = direction * (patrolStates.at(node.nodeId).distance - before.distance);
                        previous.x -= step.x;
                        previous.z -= step.y;
                        if (input.groundHeight) {
                            previous.y = input.groundHeight({previous.x, previous.z}).value_or(foot.y);
                        }
                    }
                    motions.push_back({node, {previous, foot,
                        capsule->second.height * scale, capsule->second.radius * scale}, before});
                }
            } else if (auto body = gravity.find(node.nodeId); input.groundHeight && body != gravity.end()) {
                updateModelGravity(input, root, body->second, node, objectTransform, transform, renderEnabled, patrolControlled);
            }
        }
        if (!isPreview && node.rotationAnimationEnabled) {
            // Parent animation is applied after child-local animation, so
            // transforms are accumulated in hierarchy order from root to leaf.
            transform *= nodeAnimationTransform(node, input.elapsedSeconds);
        }
        transforms.insert_or_assign(node.nodeId, transform);
        visibility.insert_or_assign(node.nodeId, renderEnabled);
        for (ModelNode& child : node.children) {
            self(self, child, transform, renderEnabled);
        }
    };

    updateNode(updateNode, document.mesh.hierarchy, glm::mat4(1.0f), true);
    for (ModelNode& node : document.mesh.additionalNodes) {
        updateNode(updateNode, node, glm::mat4(1.0f), true);
    }
    resolvePatrolContacts(motions);
    for (const auto& motion : motions) {
        const auto id = motion.node.nodeId;
        const auto& path = motion.path;
        if (motion.correction != glm::vec3(0)) {
            auto& state = patrolStates.at(id);
            state = motion.before;
            if (state.roamer) state.roamer->remaining = 0;
            else if (motion.reverse) state.returning = !state.returning;
            state.waitRemaining = motion.reverse ? document.patrols.at(id).wait : 0.15f;
            if (state.walking) state.animationTime = 0.0f;
            state.walking = false;
            const auto adjust = [&](const auto& self, const ModelNode& part) -> void {
                transforms.at(part.nodeId)[3] += glm::vec4(motion.correction, 0);
                for (const auto& child : part.children) self(self, child);
            };
            adjust(adjust, motion.node);
        }
        input.physics->moveCharacterCapsule(id, path.to, path.height, path.radius);
        auto it = patrolStates.find(id);
        if (it != patrolStates.end() && it->second.roamer && input.playerPosition) {
            auto& timer = it->second.roamer->plantIn;
            timer -= input.deltaSeconds;
            if (timer <= 0 && !input.physics->airborneFootHeight(id)) {
                mushrooms.push_back({path.to, 0, std::nullopt});
                timer = 120.0;
            }
        }
    }
    return edited;
}

} // namespace VulkCore
