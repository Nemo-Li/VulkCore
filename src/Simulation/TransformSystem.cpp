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

constexpr float pickupWalk = 1.2f;

void placeCampEquipment(PatrolState& state, const SceneDocument& document, const ModelNode& node,
    const glm::mat4& transform, glm::vec2 start, const TransformInput& input) {
    std::optional<std::uint32_t> weapon, shield;
    for (const auto& item : document.attachments) {
        if (item.owner != node.nodeId || !item.equipped) continue;
        if (item.bone == "Weapon_R") weapon = item.model;
        if (item.bone == "Weapon_L") shield = item.model;
    }
    if (!weapon && !shield) {
        state.equipment.reset();
        return;
    }
    if (state.equipment && state.equipment->weapon == weapon && state.equipment->shield == shield) return;
    auto& gear = state.equipment.emplace();
    gear.weapon = weapon;
    gear.shield = shield;
    const glm::vec2 forward(transform[2].x, transform[2].z);
    if (glm::length(forward) > 0.001f) gear.facing = glm::normalize(forward);
    const auto right = glm::vec2(gear.facing.y, -gear.facing.x);
    // Weapon_R at frame 9 of Weapon_Catch, relative to the bounds center.
    const float scale = glm::length(glm::vec3(transform[1]));
    const auto groundSpot = [&](float x, float z) {
        const auto spot = start + gear.facing * (pickupWalk + z * scale) + right * (x * scale);
        const auto floor = input.groundHeight ? input.groundHeight(spot) : std::nullopt;
        const float base = (transform * glm::vec4(node.boundsMinimum, 1)).y;
        return glm::vec3(spot.x, floor.value_or(base), spot.y);
    };
    gear.position = groundSpot(-0.38f, 1.26f);
    // Weapon_L at frame 8 of Weapon_Catch_Shield.
    if (shield) gear.shieldPosition = groundSpot(0.655f, 1.154f);
}

bool updateWeaponAttack(PatrolState& state, const SceneDocument& document, std::uint32_t id,
    glm::vec3 center, bool airborne, const TransformInput& input) {
    const bool armed = state.equipment ? state.equipment->weapon.has_value() :
        std::any_of(document.attachments.begin(), document.attachments.end(),
            [id](const auto& item) { return item.owner == id && item.equipped && item.bone == "Weapon_R"; });
    state.engaged = false;
    if (!armed || airborne || !input.playerPosition || (state.equipment && state.equipment->onGround())) state.swing.reset();
    if (!armed) return false;
    if (state.attack && state.attack->time >= StoneAttack::release) return false;
    state.attack.reset();
    state.cooldown = std::max(0.f, state.cooldown - input.deltaSeconds);
    if (airborne) return true;

    const auto delta = input.playerPosition.value_or(center) + glm::vec3(0, 1, 0) - center;
    const glm::vec2 horizontal(delta.x, delta.z);
    const float distance = glm::length(delta);
    const float fromHome = glm::length(delta + glm::vec3(state.pursuit.x, 0, state.pursuit.y));
    bool nearby = input.playerPosition && distance <= 7.f && fromHome <= 9.f;
    if (state.equipment) {
        auto& gear = *state.equipment;
        using Phase = CampEquipment::Phase;
        // A guard already fetching its weapon or in pursuit keeps following beyond the alert radius.
        constexpr float alertRange = 11.f, followRange = 16.f, campLimit = 20.f;
        const bool pursuing = gear.phase == Phase::Approach || gear.phase == Phase::Pickup || gear.phase == Phase::Held;
        nearby = input.playerPosition && fromHome <= campLimit &&
            (fromHome <= alertRange || distance <= (pursuing ? followRange : alertRange));
        if (gear.phase == Phase::Ground && nearby) gear.phase = Phase::Approach;
        if (gear.phase == Phase::Approach && !nearby) gear.phase = Phase::Ground;
        if (gear.phase == Phase::Held && !nearby && !state.swing) gear.phase = Phase::Return;
        if (gear.phase == Phase::Return && nearby) gear.phase = Phase::Held;
        if ((gear.phase == Phase::Approach || gear.phase == Phase::Return) &&
            glm::distance(state.pursuit, gear.facing * pickupWalk) < 0.001f) {
            gear.phase = gear.phase == Phase::Approach ? Phase::Pickup : Phase::PutDown;
            state.animationTime = 0;
        }
        if (gear.handling() && input.deltaSeconds > 0) {
            gear.phase = nearby ? Phase::Pickup : Phase::PutDown;
            const float step = gear.phase == Phase::Pickup ? input.deltaSeconds : -input.deltaSeconds;
            gear.time = glm::clamp(gear.time + step, 0.f, gear.totalTime());
            // Keep socket changes on the authored 30 Hz frames despite float accumulation.
            const float frame = std::round(gear.time * 30.f) / 30.f;
            if (std::abs(gear.time - frame) < 0.000001f) gear.time = frame;
            if (gear.time >= gear.totalTime()) gear.phase = Phase::Held;
            if (gear.time <= 0) gear.phase = Phase::Ground;
            if (!gear.handling()) state.animationTime = 0;
        }
        if (gear.phase != Phase::Held) return true;
    }
    state.engaged = nearby;
    if (!state.swing && state.engaged && distance <= 1.9f && state.cooldown == 0) {
        for (const auto& instance : document.mesh.skeletalAnimationInstances) {
            if (instance.ownerNodeId == id && findAnimationClip(document.mesh, instance, "Attack_Small")) {
                state.swing.emplace();
                state.animationTime = 0;
                break;
            }
        }
    }
    if (state.swing) {
        auto& swing = *state.swing;
        if (swing.time < WeaponAttack::strike && glm::length(horizontal) > 0.001f)
            swing.facing = glm::normalize(horizontal);
        const float previous = swing.time;
        swing.time += input.deltaSeconds;
        if (previous < WeaponAttack::strike && swing.time >= WeaponAttack::strike && input.physics)
            input.physics->hitPlayerWithWeapon(center, swing.facing);
        if (swing.time >= WeaponAttack::duration) {
            state.swing.reset();
            if (state.equipment && !nearby) state.equipment->phase = CampEquipment::Phase::Return;
            state.cooldown = 0.8f;
            state.animationTime = 0;
        }
    }
    return true;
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

bool updateEnemyPatrol(SimulationWorld& world, const SceneDocument& document, const EnemyPatrol& config, PatrolState& state, const ModelNode& node,
    glm::mat4& transform, bool visible, bool airborne, const TransformInput& input
) {
    const float deltaSeconds = input.deltaSeconds;
    const float routeLength = glm::length(config.offset);
    if (!config.enabled || !visible || input.editing) {
        state = {};
        return false;
    }

    const glm::vec3 center(transform * glm::vec4((node.boundsMinimum + node.boundsMaximum) * 0.5f, 1.0f));
    const glm::vec2 start(center.x, center.z);
    const bool camp = !config.plantsMushrooms && routeLength < 0.01f;
    const bool wasWalking = state.walking;
    const bool wasReturning = state.returning;
    glm::vec2 direction(0);
    glm::vec2 combatFacing(0);
    if (config.plantsMushrooms) {
        if (!roam(world, state, config, airborne, input)) return false;
        direction = state.roamer->heading;
    } else {
        if (camp) placeCampEquipment(state, document, node, transform, start, input);
        else state.equipment.reset();
        if (!camp) direction = config.offset / routeLength;
        state.walking = false;
        const auto current = start + direction * state.distance + state.pursuit;
        glm::vec3 currentCenter(current.x, center.y, current.y);
        if (input.groundHeight && input.playerPosition) {
            if (auto ground = input.groundHeight(current)) currentCenter.y = *ground + 1.f;
        }
        if (!updateWeaponAttack(state, document, node.nodeId, currentCenter, airborne, input))
            updateStoneAttack(state, document.mesh, node.nodeId, currentCenter, airborne, input);
        const bool fetching = state.equipment && (state.equipment->phase == CampEquipment::Phase::Approach ||
            state.equipment->phase == CampEquipment::Phase::Return);
        const bool grabbing = state.equipment && state.equipment->handling();
        const bool paused = airborne || state.attack || state.swing || grabbing;
        if (grabbing) combatFacing = state.equipment->facing;
        if (!paused && (fetching || state.engaged || state.pursuit != glm::vec2(0))) {
            auto delta = -state.pursuit;
            if (fetching) delta += state.equipment->facing * pickupWalk;
            else if (state.engaged) delta = glm::vec2(input.playerPosition->x, input.playerPosition->z) - current;
            const float distance = glm::length(delta);
            if (distance > 0.001f) combatFacing = delta / distance;
            const float step = std::min(config.speed * deltaSeconds, distance - (state.engaged ? 1.55f : 0.f));
            if (step > 0 && (!input.groundHeight || input.groundHeight(current + combatFacing * step))) {
                state.pursuit += combatFacing * step;
                state.walking = true;
            }
            if (!fetching && !state.engaged && distance <= 0.001f) state.pursuit = glm::vec2(0);
        } else if (!paused && !camp && state.waitRemaining > 0.0f) {
            state.waitRemaining = std::max(0.0f, state.waitRemaining - deltaSeconds);
        } else if (!paused && !camp) {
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

    const glm::vec2 position = state.roamer ? state.roamer->position : start + direction * state.distance + state.pursuit;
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
    float yaw = (camp ? 0.f : std::atan2(facing.x, facing.y)) + glm::radians(config.facingOffsetDegrees);
    if (state.attack || state.swing || combatFacing != glm::vec2(0)) {
        const auto aim = state.attack ? state.attack->facing : state.swing ? state.swing->facing : combatFacing;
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
    float bodyRadius;
    PatrolState* walkingGuard;
    PatrolState before;
    glm::vec3 correction{0.0f};
    bool blocked = false;
    bool reverse = false;
};

// Try a sideways stride around a crowded approach before stopping a guard.
// Check against the other planned strides, including stationary and airborne reservations.
void steerGuards(std::vector<PatrolMotion>& motions, const TransformInput& input) {
    for (auto& motion : motions) {
        if (!motion.walkingGuard) continue;
        auto& path = motion.path;
        const auto blocked = [&](const PhysicsWorld::CapsuleMotion& candidate) {
            return std::any_of(motions.begin(), motions.end(), [&](const auto& other) {
                return &motion != &other && PhysicsWorld::characterPathsCollide(candidate, other.path);
            });
        };
        const auto step = path.to - path.from;
        auto& guard = *motion.walkingGuard;
        auto& gear = *guard.equipment;
        // Another guard may already be home, standing on the exact pickup mark.
        // Allow the last arm's length of the return to be covered by the put-down.
        if (gear.phase == CampEquipment::Phase::Return &&
            glm::distance(motion.before.pursuit, gear.facing * pickupWalk) < motion.bodyRadius && blocked(path)) {
            gear.phase = CampEquipment::Phase::PutDown;
            guard.animationTime = 0;
            continue;
        }
        auto probe = path;
        const float length = glm::length(step);
        if (length < 0.0001f) continue;
        const float lookAhead = guard.engaged ? std::max(1.f, 0.55f / length) : 1.f;
        probe.to = path.from + step * lookAhead;
        if (!blocked(probe)) continue;
        const glm::vec2 forward(step.x, step.z);
        glm::vec2 right(step.z, -step.x);
        // Prefer the open flank instead of sending an entire column around the same side.
        float crowd = 0;
        for (const auto& other : motions) {
            if (&other == &motion) continue;
            const auto delta = other.path.to - path.from;
            const float distance = glm::length(delta);
            if (distance > 0.001f && distance < path.radius + other.path.radius + 1.5f)
                crowd += glm::dot(right, glm::vec2(delta.x, delta.z)) / (distance * distance);
        }
        // Stay on the chosen side of the approach line while rounding the front rank.
        const float side = glm::dot(right, motion.before.pursuit);
        const bool committed = guard.engaged && std::abs(side) > 0.1f * length;
        if (committed ? side < 0 : crowd > 0) right = -right;
        for (float angle : {30.f, 60.f, 90.f, 120.f, 150.f, -30.f, -60.f, -90.f, -120.f, -150.f}) {
            const auto turn = glm::radians(angle);
            const auto stride = forward * std::cos(turn) + right * std::sin(turn);
            probe.to = path.from + glm::vec3(stride.x, step.y, stride.y) * lookAhead;
            if (blocked(probe)) continue;
            auto candidate = path;
            candidate.to = path.from + glm::vec3(stride.x, step.y, stride.y);
            if (input.groundHeight) {
                const auto y = input.groundHeight({candidate.to.x, candidate.to.z});
                if (!y) continue;
                candidate.to.y = *y;
            }
            if (blocked(candidate)) continue;
            motion.correction = candidate.to - path.to;
            path.to = candidate.to;
            break;
        }
    }
}

// Kinematic actors cannot push each other. Resolve all intended steps before
// submitting targets, including chains where a stopped actor blocks a follower.
void resolvePatrolContacts(std::vector<PatrolMotion>& motions) {
    const auto stop = [](PatrolMotion& motion, bool reverse) {
        motion.correction += motion.path.from - motion.path.to;
        motion.path.to = motion.path.from;
        motion.blocked = true;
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
    const bool kinematic = patrolControlled || input.editing;
    if (kinematic || !lastTransform || *lastTransform != transform) {
        const glm::vec3 halfSize = (node.boundsMaximum - node.boundsMinimum) * 0.5f;
        const glm::vec3 halfExtents = glm::max(glm::vec3(0.02f),
            glm::abs(glm::vec3(transform[0])) * halfSize.x +
            glm::abs(glm::vec3(transform[1])) * halfSize.y +
            glm::abs(glm::vec3(transform[2])) * halfSize.z);
        glm::vec3 bodyCenter = center;
        // An editor move or resize can place the box under a rising terrain surface.
        if (const auto ground = input.groundHeight ? input.groundHeight({center.x, center.z}) : std::nullopt;
            !input.editing && ground && center.y - halfExtents.y < *ground - 0.03f) {
            bodyCenter.y = *ground + halfExtents.y + 0.02f;
        }
        input.physics->placeGravityBox(node.nodeId, bodyCenter, halfExtents, kinematic);
    }
    if (kinematic) {
        // Recreate the dynamic pose on the first frame back in play.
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
    if (input.physics) {
        for (auto id : colliderResets) {
            input.physics->removeStaticMesh(id);
            input.physics->removeGravityBox(id);
            input.physics->removeCharacterCapsule(id);
        }
        colliderResets.clear();
    }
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
                                bool parentRenderEnabled,
                                ColliderType inherited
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
            !(input.cutAway && input.cutAway(node.nodeId)) &&
            !document.removed.contains(node.nodeId);
        glm::mat4 transform = isPreview
            ? input.previewTransform
            : objectTransform * nodeManualTransform(node, root, input.modelCenter, input.modelScale);
        const auto patrol = document.patrols.find(node.nodeId);
        const auto before = patrol != document.patrols.end() ? patrolStates[node.nodeId] : PatrolState{};
        const auto airborneY = input.physics && patrol != document.patrols.end() && !input.editing && !isPreview
            ? input.physics->airborneFootHeight(node.nodeId) : std::nullopt;
        const bool patrolControlled = patrol != document.patrols.end() &&
            updateEnemyPatrol(*this, document, patrol->second, patrolStates[node.nodeId], node, transform,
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
                        const auto& state = patrolStates.at(node.nodeId);
                        auto step = state.pursuit - before.pursuit;
                        if (state.distance != before.distance)
                            step += glm::normalize(patrol->second.offset) * (state.distance - before.distance);
                        previous.x -= step.x;
                        previous.z -= step.y;
                        if (input.groundHeight) {
                            previous.y = input.groundHeight({previous.x, previous.z}).value_or(foot.y);
                        }
                    }
                    const float height = capsule->second.height * scale;
                    const float radius = capsule->second.radius * scale;
                    auto* guard = patrolControlled && patrolStates.at(node.nodeId).equipment
                        ? &patrolStates.at(node.nodeId) : nullptr;
                    // Reserve elbow room between guards without expanding weapon or player hit tests.
                    const float clearance = guard ? std::min(radius + 0.22f, height * 0.5f) : radius;
                    motions.push_back({node, {previous, foot, height, clearance}, radius,
                        guard && guard->walking ? guard : nullptr, before});
                }
            } else if (auto body = gravity.find(node.nodeId); (input.groundHeight || input.editing) && body != gravity.end()) {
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
        const auto setting = document.staticColliders.find(node.nodeId);
        const auto type = setting == document.staticColliders.end() ? inherited : setting->second;
        const bool byPart = type == ColliderType::TriangleMesh || type == ColliderType::Compound;
        if (input.physics && type != ColliderType::None && (byPart ? !node.meshPartIndices.empty() : node.hasBounds)) {
            if (renderEnabled && !isPreview) input.physics->updateStaticMesh(document.mesh, node, transform, type);
            else input.physics->removeStaticMesh(node.nodeId);
        }
        for (ModelNode& child : node.children) {
            self(self, child, transform, renderEnabled, byPart ? type : ColliderType::None);
        }
    };

    updateNode(updateNode, document.mesh.hierarchy, glm::mat4(1.0f), true, ColliderType::None);
    for (ModelNode& node : document.mesh.additionalNodes) {
        updateNode(updateNode, node, glm::mat4(1.0f), true, ColliderType::None);
    }
    steerGuards(motions, input);
    resolvePatrolContacts(motions);
    for (const auto& motion : motions) {
        const auto id = motion.node.nodeId;
        const auto& path = motion.path;
        if (motion.blocked) {
            auto& state = patrolStates.at(id);
            // A blocked step must not rewind an attack or its cooldown.
            state.pursuit = motion.before.pursuit;
            if (motion.before.roamer) {
                state.roamer = motion.before.roamer;
                state.roamer->remaining = 0;
                state.waitRemaining = motion.reverse ? document.patrols.at(id).wait : 0.15f;
            } else if (state.distance != motion.before.distance) {
                state.distance = motion.before.distance;
                state.returning = motion.reverse ? !motion.before.returning : motion.before.returning;
                state.waitRemaining = motion.reverse ? document.patrols.at(id).wait : 0.15f;
            }
            state.animationTime = motion.before.walking ? 0.f : motion.before.animationTime + input.deltaSeconds;
            state.walking = false;
        } else if (motion.correction != glm::vec3(0)) {
            patrolStates.at(id).pursuit += glm::vec2(motion.correction.x, motion.correction.z);
        }
        if (motion.correction != glm::vec3(0)) {
            const auto adjust = [&](const auto& self, const ModelNode& part) -> void {
                transforms.at(part.nodeId)[3] += glm::vec4(motion.correction, 0);
                for (const auto& child : part.children) self(self, child);
            };
            adjust(adjust, motion.node);
        }
        input.physics->moveCharacterCapsule(id, path.to, path.height, motion.bodyRadius);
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
