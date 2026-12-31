#include "vulkcore/Renderer/Renderer.hpp"
#include "vulkcore/Geometry/PlaneSlice.hpp"
#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>

namespace VulkCore {
namespace {
using glm::mat4;
using glm::vec3;
using glm::vec4;
constexpr vec3 up(0, 1, 0);

TerrainChunkBounds transformedBounds(vec3 lo, vec3 hi, const mat4& pose) {
    const vec3 center(pose * vec4((lo + hi) * 0.5f, 1));
    const auto half = (hi - lo) * 0.5f;
    const auto extent =
        glm::abs(vec3(pose[0])) * half.x + glm::abs(vec3(pose[1])) * half.y + glm::abs(vec3(pose[2])) * half.z;
    return {center - extent, center + extent};
}

struct Surface {
    const MeshPart& part;
    mat4 pose;
    std::uint32_t material;
};
} // namespace

void Renderer::advanceSwordCuts(float dt) {
    if (editor_.sceneEditMode_ && !sword_.pieces.empty()) {
        // Gameplay destruction never touches the document or the placement file.
        const bool restoreTrees = !sword_.felled.empty();
        const auto material = sword_.material;
        sword_ = {};
        sword_.material = material;
        physicsWorld_->clearSliceBodies();
        meadowDetails_.restoreStones();
        if (restoreTrees) refreshPlacementInstances();
    }
    sword_.releaseAge += dt;
    sword_.contactAge += dt;
    for (auto& piece : sword_.pieces)
        piece.age += dt;
}

void Renderer::applySwordKick(UniformBufferObject& camera) const {
    // Apply in view space after the follow camera. No drift in the input angles.
    const float t = sword_.releaseAge, hit = sword_.contactAge;
    if (t > .9f && hit > .55f) return;
    const float impulse = std::exp(-7.f * t);
    const float contact = std::exp(-10.f * hit);
    const auto jolt = [&](float hz) {
        return impulse * std::sin(t * hz + .9f) + .65f * contact * std::sin(hit * hz + .55f);
    };
    const auto roll = glm::rotate(mat4(1), .019f * jolt(68), vec3(0, 0, 1));
    const auto pitch = glm::rotate(mat4(1), .021f * jolt(86), vec3(1, 0, 0));
    camera.view = roll * pitch * glm::rotate(mat4(1), .011f * jolt(123), up) * camera.view;
    const float zoom = 1.f + .19f * impulse - .12f * std::exp(-3.8f * t) - .04f * contact;
    camera.projection[0][0] *= zoom;
    camera.projection[1][1] *= zoom;
}

void Renderer::appendSwordSparks(std::size_t limit) {
    const auto first = static_cast<std::uint32_t>(particleVertices_.size());
    for (const auto& piece : sword_.pieces) {
        const float t = piece.age;
        if (t > .54f) continue;
        const vec3 forward = glm::cross(piece.axis, up);
        for (int i = 0; i < 34 && particleVertices_.size() + 3 <= limit; ++i) {
            const float fade = 1.f - t / (.23f + .05f * (i % 7));
            if (fade <= 0) continue;
            const float a = 2.4f * i;
            const vec3 radial = std::cos(a) * piece.axis + std::sin(a) * forward;
            const auto velocity = radial * (2.f + .85f * (i % 6)) + up * (.67f * ((i * 5) % 11) - 1.2f);
            const auto p = piece.pivot + radial * .18f + t * (velocity - up * 8.f * t);
            const auto side =
                cameraUp_ * glm::dot(cameraRight_, velocity) - cameraRight_ * glm::dot(cameraUp_, velocity);
            const auto w = side * (.007f * fade);
            const auto tip = p + (velocity - up * 16.f * t) * (.066f * fade);
            const auto color = i % 3 ? vec4(2.6f, 1.2f, .24f, fade) : vec4(.21f, 2.1f, 3.4f, fade);
            for (auto point : {p - w, p + w, tip})
                particleVertices_.push_back({(point - modelCenter_) * modelScale_, glm::vec2(.5f), color});
        }
    }
    const auto count = static_cast<std::uint32_t>(particleVertices_.size()) - first;
    if (count)
        particleDrawRanges_.push_back({std::nullopt, first, count, ParticleSystemSettings::BlendMode::Additive});

    // A broken lip of earth on both sides of the wave. Stagger each burst by the
    // propagation time and keep the flying shards depth tested in world space.
    if (sword_.releaseAge > .94f || !terrainScene_) return;
    const auto start = static_cast<std::uint32_t>(particleVertices_.size());
    const auto across = glm::cross(up, sword_.forward);
    for (int i = 0; i < 76 && particleVertices_.size() + 6 <= limit; ++i) {
        const auto f = float(i);
        const auto outward = i % 2 ? across : -across;
        const float width = 1.f + .26f * (i % 19) + .32f * std::sin(3.7f * f);
        const float z = i < 38 ? 2.2f - .86f * width : .29f * (i - 38);
        const float t = sword_.releaseAge - std::max(width / 26.f, z / 29.f);
        if (t < 0 || t >= .54f) continue;
        vec3 center = sword_.origin + outward * width + sword_.forward * z;
        const auto y = terrainScene_->renderedHeightAtWorld({center.x, center.z});
        if (!y) continue;
        center.y = *y + t * (2.75f + .52f * (i % 9) - 12.8f * t);
        center += outward * (t * (1.1f + .65f * (i % 4)));
        const float a = 2.4f * f + t * (8.f + i % 7);
        const float r = (.042f + .016f * (i % 7)) * (1.f - glm::smoothstep(.29f, .54f, t));
        const vec3 h = r * (std::sin(a) * cameraRight_ + std::cos(a) * cameraUp_);
        const vec3 w = .69f * r * (std::cos(a) * cameraRight_ - std::sin(a) * cameraUp_);
        const auto chip = [&](vec3 offset, vec3 color) {
            particleVertices_.push_back(
                {(center + offset - modelCenter_) * modelScale_, glm::vec2(.5f), vec4(color, 1)});
        };
        const vec3 soil(.066f, .031f, .029f);
        const vec3 rim = glm::mix(vec3(2.6f, .74f, .12f), vec3(.28f, .18f, .11f), glm::smoothstep(.025f, .24f, t));
        chip(-w, soil);
        chip(w, soil);
        chip(1.3f * h, soil);
        chip(-w, rim);
        chip(-.66f * h, rim);
        chip(w, soil);
    }
    const auto chips = static_cast<std::uint32_t>(particleVertices_.size()) - start;
    if (chips)
        particleDrawRanges_.push_back({std::nullopt, start, chips, ParticleSystemSettings::BlendMode::Alpha});
}

bool Renderer::sweepSword(const SwordSweep& sweep) {
    if (!sword_.material || !terrainScene_) return false;
    auto& doc = session_.document_;
    const auto& mesh = doc.mesh;
    const auto before = sword_.pieces.size();
    const auto face = *sword_.material;
    const auto indices = std::span(mesh.indices);
    const auto split = [&](std::span<const Surface> surfaces, vec3 hit, bool tree, const TerrainProp* stone, bool solid) {
        // Bound temporary allocation as well as the per-frame Vulkan buffers.
        constexpr std::size_t budget = 600000;
        std::size_t total = sword_.vertices.size();
        for (const auto& src : surfaces)
            if (!src.part.instances.count || stone) total += src.part.indexCount;
        if (total > budget) return false;

        PlaneSlice cut{hit, sweep.normal()};
        SwordState::Piece piece{};
        const auto record = [&](bool top, std::size_t start, std::uint32_t material, bool cap = false) {
            auto& verts = top ? cut.upper : cut.lower;
            if (verts.size() == start) return;
            auto& draw = (top ? piece.upper : piece.lower).emplace_back();
            draw.indices = {static_cast<unsigned>(start), static_cast<unsigned>(verts.size() - start)};
            draw.sliced = true;
            draw.materialIndex = material;
            draw.transform = mat4(1);
            draw.cutHeat = cap ? 1.f : 0.f;
            TerrainChunkBounds box{verts[start].position, verts[start].position};
            for (auto& v : std::span(verts).subspan(start)) {
                box.minimum = glm::min(box.minimum, v.position);
                box.maximum = glm::max(box.maximum, v.position);
                if (stone) {
                    // The original UV and RGB encode strata, tone, wear, cavities and sky exposure.
                    // Only freshly exposed faces lack those attributes.
                    v.terrainMapping = stone->rockSliceProfile(v.position, cap);
                    if (cap) {
                        v.texCoord = {v.terrainMapping.x, .42f};
                        v.color = vec4(.04f, .08f, .82f, 1);
                    }
                }
                if (tree && !cap) v.boneWeights = vec4(hit, v.boneWeights.w);
            }
            draw.bounds = box;
        };
        for (const auto& [part, pose, material] : surfaces) {
            if (part.instances.count && !stone) {
                // Meadow leaves are instanced quads, separate from the wood.
                if (!tree) return false;
                auto& leaves = piece.upper.emplace_back();
                leaves.indices = part.indexRange(0);
                leaves.instances = part.instances;
                leaves.materialIndex = material;
                leaves.transform = pose;
                leaves.tree = true;
                continue;
            }
            const auto lower = cut.lower.size(), upper = cut.upper.size();
            cut.append(mesh.vertices, indices.subspan(part.firstIndex, part.indexCount), pose);
            record(false, lower, material);
            record(true, upper, material);
        }
        if (cut.edges.empty() || cut.lower.empty() || cut.upper.empty()) return false;
        const auto lower = cut.lower.size(), upper = cut.upper.size();
        cut.cap();
        const auto interior = stone ? surfaces.front().material : face;
        record(false, lower, interior, true);
        record(true, upper, interior, true);
        if (sword_.vertices.size() + cut.lower.size() + cut.upper.size() > budget) return false;

        piece.pivot = hit;
        const float side = glm::dot(hit - sweep.from, sweep.across()) < 0 ? -1.f : 1.f;
        const auto direction = glm::normalize(sweep.forward + side * (tree ? 1.25f : .34f) * sweep.across());
        piece.axis = glm::cross(up, direction);
        if (!stone) {
            // Trees and decorative props retain their authored fall animation.
            piece.angle = tree ? 1.31f : 1.12f;
            const auto rotation = glm::rotate(mat4(1), piece.angle, piece.axis);
            float clearance = 1.1f;
            if (!tree) {
                float baseExtent = 0, topExtent = 0;
                for (const auto& v : cut.lower)
                    baseExtent = std::max(baseExtent, glm::dot(direction, v.position - hit));
                for (const auto& v : cut.upper)
                    topExtent = std::max(topExtent, -glm::dot(direction, vec3(rotation * vec4(v.position - hit, 0))));
                clearance = glm::clamp(baseExtent + topExtent + .04f, .65f, 4.f);
            }
            piece.slide = direction * clearance;
            vec3 bottom(0, std::numeric_limits<float>::max(), 0);
            for (const auto& v : cut.upper) {
                const vec3 p = piece.slide + hit + vec3(rotation * vec4(v.position - hit, 0));
                if (p.y < bottom.y) bottom = p;
            }
            const auto ground = terrainScene_->renderedHeightAtWorld({bottom.x, bottom.z});
            piece.drop = ground.value_or(hit.y - 1.f) - bottom.y + .015f;
        }
        if (solid) {
            try {
                if (stone) piece.rockBody = physicsWorld_->addSplitRock(cut.lower, cut.upper, direction);
                else physicsWorld_->addSliceBase(cut.lower);
            } catch (const std::runtime_error& e) {
                std::cerr << "Skipping invalid sword collider: " << e.what() << '\n';
                return false;
            }
        }
        const auto store = [&](auto& draws, const auto& vertices) {
            for (auto& draw : draws)
                if (draw.sliced) draw.indices.firstIndex += static_cast<unsigned>(sword_.vertices.size());
            sword_.vertices.insert(sword_.vertices.end(), vertices.begin(), vertices.end());
        };
        store(piece.lower, cut.lower);
        store(piece.upper, cut.upper);
        ++sliceRevision_;
        sword_.pieces.push_back(std::move(piece));
        return true;
    };

    const auto contact = [&](const TerrainChunkBounds& box, vec3& hit) {
        const auto size = (box.maximum - box.minimum) * .5f;
        const auto center = box.minimum + size;
        if (!sweep.crosses(center, std::max(size.x, size.z), size.y, hit)) return false;
        hit += center - hit - sweep.normal() * glm::dot(center - hit, sweep.normal());
        return true;
    };
    std::vector<Surface> surfaces;
    for (const auto& list : {std::span(forestInstances_), std::span(placementInstances_)}) {
        for (const auto& instance : list) {
            if (sword_.felled.contains(&instance)) continue;
            const auto& model = forestModels_[instance.modelIndex];
            const auto& pose = instance.transform;
            const bool tree = model.meadowCrown.has_value();
            vec3 hit;
            if (tree) {
                if (!sweep.crosses(vec3(pose[3]) + up * 2.f, .36f, 2.f, hit)) continue;
                const vec3 base(pose[3]);
                hit = base + up * (glm::dot(hit - base, sweep.normal()) / sweep.normal().y);
            } else if (!contact(transformedBounds(model.bounds.minimum, model.bounds.maximum, pose), hit))
                continue;
            surfaces.clear();
            for (const auto& part : model.parts)
                surfaces.push_back({part, pose, part.materialIndex});
            if (split(surfaces, hit, tree, nullptr, false)) {
                sword_.felled.insert(&instance);
                if (tree) {
                    for (auto& draw : sword_.pieces.back().upper)
                        if (draw.tree) draw.bounds = model.bounds;
                    grassCoverage_.removeTreeBillboard(vec3(pose[3]));
                    std::erase_if(terrainCrowns_, [&](vec4 c) { return c.x == pose[3].x && c.z == pose[3].z; });
                }
            }
        }
    }

    if (meadowDetailModel_) {
        const auto& parts = forestModels_[*meadowDetailModel_].parts;
        bool changed = false;
        for (const auto& stone : meadowDetails_.colliders()) {
            const auto& pose = stone.transform;
            const vec3 foot(pose[3]);
            const float radius = std::max(glm::length(vec3(pose[0])), glm::length(vec3(pose[2])));
            vec3 hit;
            if (!sweep.crosses(foot + up * glm::length(vec3(pose[1])) * .5f, radius, glm::length(vec3(pose[1])),
                               hit))
                continue;
            const auto& part = parts.at(stone.part);
            const Surface rock{part, pose, part.materialIndex};
            if (split({&rock, 1}, hit, false, &stone, true)) {
                meadowDetails_.cutStone(foot);
                changed = true;
            }
        }
        if (changed) {
            const auto p = playerController_.position();
            meadowDetails_.updateColliders(*terrainScene_, {p.x, p.z});
            physicsWorld_->updateTerrainProps(mesh, parts, meadowDetails_.colliders());
        }
    }

    // Keep animated actors (including their equipped weapons) on the Q -> R path.
    for (const auto& resource : doc.models) {
        const auto id = resource.rootNodeId;
        if (resource.playerModel || doc.characterCapsules.contains(id) || doc.patrols.contains(id) ||
            sword_.hiddenNodes.contains(id) || !isSceneNodeRenderEnabled(id) ||
            std::any_of(doc.attachments.begin(), doc.attachments.end(),
                        [&](const auto& a) { return a.model == id; }) ||
            sceneAnimation(id))
            continue;
        const auto* root = findSceneNodeById(doc.mesh, id);
        vec3 hit;
        if (!root || !root->hasBounds ||
            !contact(transformedBounds(root->boundsMinimum, root->boundsMaximum, transformForSceneNode(id)), hit))
            continue;
        surfaces.clear();
        const auto collect = [&](auto& self, const ModelNode& node, int material) -> void {
            if (!isSceneNodeRenderEnabled(node.nodeId)) return;
            if (node.materialOverride >= 0) material = node.materialOverride;
            for (const auto index : node.meshPartIndices) {
                const auto& part = mesh.parts[index];
                surfaces.push_back({part, transformForSceneNode(node.nodeId),
                                    material < 0 ? part.materialIndex : static_cast<unsigned>(material)});
            }
            for (const auto& child : node.children)
                self(self, child, material);
        };
        collect(collect, *root, -1);
        const bool gravity = session_.simulation_.gravity.contains(id);
        if (split(surfaces, hit, false, nullptr, gravity)) {
            if (gravity) physicsWorld_->removeGravityBox(id);
            sword_.hiddenNodes.insert(id);
            for (const auto& s : surfaces)
                sword_.hiddenNodes.insert(s.part.nodeId);
        }
    }
    return before != sword_.pieces.size();
}

void Renderer::extractSwordCuts(RenderWorldView& world, RenderPacket& packet) {
    if (sword_.pieces.empty()) return;
    world.visible = [this](auto id) { return !sword_.hiddenNodes.contains(id) && isSceneNodeRenderEnabled(id); };
    world.severed = [this](const ForestInstance& t) { return sword_.felled.contains(&t); };
    packet.sliceVertices = sword_.vertices;
    packet.sliceRevision = sliceRevision_;
    auto& draws = sword_.draws;
    draws.clear();
    for (const auto& piece : sword_.pieces) {
        const float t = piece.age;
        mat4 motion(1);
        if (piece.rockBody) {
            motion = physicsWorld_->rockRenderTransform(*piece.rockBody).value_or(mat4(1));
        } else {
            const float separate = 1.f - std::pow(1.f - glm::clamp(t / .16f, 0.f, 1.f), 3.f);
            const float fall = glm::clamp((t - .24f) / .86f, 0.f, 1.f);
            const float lift = .46f * separate * (1.f - fall * fall) + .32f * std::sin(fall * glm::pi<float>());
            const vec3 travel = piece.slide * (.37f * separate + .63f * fall) + up * (lift + piece.drop * fall * fall);
            motion = glm::translate(mat4(1), piece.pivot + travel) *
                     glm::rotate(mat4(1), piece.angle * fall * fall, piece.axis) *
                     glm::translate(mat4(1), -piece.pivot);
        }
        for (const auto* group : {&piece.lower, &piece.upper}) {
            for (auto draw : *group) {
                if (group == &piece.upper) draw.transform = motion * draw.transform;
                draw.cutHeat *= 2.4f * std::exp(-2.6f * t);
                draws.push_back(draw);
            }
        }
    }
    world.fragments = draws;
}
} // namespace VulkCore
