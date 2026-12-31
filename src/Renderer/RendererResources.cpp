#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <iostream>
#include <fstream>
#include <sstream>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>
#include "SceneLoadTask.hpp"
#include "vulkcore/Renderer/Frustum.hpp"
#include "vulkcore/Renderer/SceneProjection.hpp"
#include "vulkcore/Terrain/CliffMaterial.hpp"
#include "vulkcore/Terrain/MeadowTrees.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

#include <charconv>
#include <future>
#include <map>

namespace VulkCore {
using namespace renderer_detail;
namespace {

struct MistPuff {
    glm::vec4 centerAndDensity;
    glm::vec4 inverseRadiiAndSeed;
    float distance;
};

auto mistCellRandom(int x, int z) {
    std::uint32_t seed = static_cast<std::uint32_t>(x) * 747796405u +
        static_cast<std::uint32_t>(z) * 2891336453u + 277803737u;
    return [seed]() mutable {
        seed = seed * 747796405u + 2891336453u;
        const std::uint32_t word = ((seed >> ((seed >> 28u) + 4u)) ^ seed) * 277803737u;
        return static_cast<float>((word ^ (word >> 22u)) >> 8u) * (1.0f / 16777216.0f);
    };
}

void sortNearestPuffs(std::vector<MistPuff>& puffs, std::size_t count) {
    std::partial_sort(puffs.begin(), puffs.begin() + count, puffs.end(),
        [](const MistPuff& a, const MistPuff& b) { return a.distance < b.distance; });
}

void fillFloatingMist(UniformBufferObject& ubo, const TerrainScene& terrain,
                      float opacity, float time, const glm::mat4& clipFromWorld) {
    constexpr float cellSize = 185.0f;
    constexpr float maximumDistance = 1150.0f;
    constexpr float driftAmplitude = 17.0f;
    const glm::vec3 camera = (glm::vec3(ubo.cameraPosition) - glm::vec3(ubo.model[3])) / ubo.cameraPosition.w;
    const glm::vec2 cameraXZ(camera.x, camera.z);
    const float searchRadius = maximumDistance + driftAmplitude;
    const glm::ivec2 first(glm::floor((cameraXZ - searchRadius) / cellSize));
    const glm::ivec2 last(glm::floor((cameraXZ + searchRadius) / cellSize));

    std::vector<MistPuff> visible;
    for (int z = first.y; z <= last.y; ++z) {
        for (int x = first.x; x <= last.x; ++x) {
            // Seed each world cell so translating or rotating the camera keeps the same wisps.
            auto random = mistCellRandom(x, z);
            if (random() < 0.37f) continue;
            const float jitterX = random();
            const float jitterZ = random();
            const glm::vec2 anchor = (glm::vec2(x, z) + 0.15f + glm::vec2(jitterX, jitterZ) * 0.70f) * cellSize;
            const float phase = random() * 6.2831853f;
            const glm::vec2 drift = glm::vec2(1.0f, 0.44f) * (driftAmplitude * std::sin(time * 0.075f + phase));
            const glm::vec2 position = anchor + drift;
            const float distance = glm::distance(cameraXZ, position);
            const float fade = glm::smoothstep(110.0f, 210.0f, distance) *
                (1.0f - glm::smoothstep(850.0f, maximumDistance, distance));
            if (fade <= 0.0f) continue;

            const auto height = terrain.renderedHeightAtWorld(anchor);
            if (!height) continue;
            const float radiusX = std::lerp(48.0f, 98.0f, random());
            const float radiusY = std::lerp(10.0f, 25.0f, random());
            const float radiusZ = std::lerp(24.0f, 58.0f, random());
            const glm::vec3 radii(radiusX, radiusY, radiusZ);
            const float clearance = std::lerp(9.0f, 32.0f, random());
            const glm::vec3 center(position.x,
                *height + radiusY * 0.63f + clearance + 2.0f * std::sin(time * 0.11f + phase), position.y);
            if (isOutsideVulkanFrustum(clipFromWorld, center - radii, center + radii)) continue;
            visible.push_back({glm::vec4(center, fade * std::lerp(0.42f, 1.0f, random())),
                               glm::vec4(1.0f / radii, random() * 51.0f), distance});
        }
    }
    const std::size_t count = std::min(visible.size(), ubo.mistCenters.size());
    sortNearestPuffs(visible, count);
    ubo.floatingMist = glm::vec4(static_cast<float>(count), opacity, time, 0.0f);
    for (std::size_t i = 0; i < count; ++i) {
        ubo.mistCenters[i] = visible[i].centerAndDensity;
        ubo.mistInverseRadii[i] = visible[i].inverseRadiiAndSeed;
    }
}

} // namespace

bool Renderer::importModelResource(
    const std::filesystem::path& path,
    std::optional<std::uint32_t> preferredRootNodeId,
    bool playerModel,
    bool rebuildResources
) {
    resourceImportFailed_ = false;
    resourceImportStatus_.clear();

    if (path.empty()) {
        resourceImportFailed_ = true;
        resourceImportStatus_ = "Enter a model file path before importing.";
        return false;
    }

    std::error_code error;
    std::filesystem::path resolvedPath = path;
    if (resolvedPath.is_relative()) {
        const std::filesystem::path absolutePath = std::filesystem::absolute(
            resolvedPath,
            error
        );
        if (!error) {
            resolvedPath = absolutePath;
        }
        error.clear();
    }
    if (!std::filesystem::is_regular_file(resolvedPath, error)) {
        resourceImportFailed_ = true;
        resourceImportStatus_ = "Model file was not found: " + resolvedPath.string();
        return false;
    }
    resolvedPath = normalizedPath(resolvedPath);

    MeshData importedMesh;
    try {
        ModelResourceCacheEntry& cache = modelResourceCache_[resolvedPath.string()];
        if (cache.mesh != nullptr) {
            importedMesh = *cache.mesh;
        } else {
            if (!cache.error.empty()) {
                throw std::runtime_error(cache.error);
            }
            auto loadedMesh = std::make_shared<MeshData>(loadModelMesh(resolvedPath));
            if (loadedMesh->vertices.empty() || loadedMesh->indices.empty()) {
                throw std::runtime_error("the imported model contains no renderable triangles");
            }
            cache.mesh = std::move(loadedMesh);
            cache.error.clear();
            discoverModelTextureResources(resolvedPath, cache);
            importedMesh = *cache.mesh;
        }
        if (!importedMesh.hierarchy.hasBounds) {
            throw std::runtime_error("the imported model has no bounds");
        }
        const glm::vec3 extent = importedMesh.hierarchy.boundsMaximum - importedMesh.hierarchy.boundsMinimum;
        if (!std::isfinite(extent.x) || !std::isfinite(extent.y) || !std::isfinite(extent.z) ||
            std::max({extent.x, extent.y, extent.z}) <= std::numeric_limits<float>::epsilon()) {
            throw std::runtime_error("the imported model has no measurable bounds");
        }
    } catch (const std::exception& importError) {
        resourceImportFailed_ = true;
        resourceImportStatus_ = "Import failed: " + std::string(importError.what());
        return false;
    }

    ModelNode preservedSunNode;
    MaterialData preservedSunMaterial;
    const bool preserveSun = sunPresent_;
    if (preserveSun) {
        const auto sunNodeIt = std::find_if(
            session_.document_.mesh.additionalNodes.begin(),
            session_.document_.mesh.additionalNodes.end(),
            [this](const ModelNode& node) {
                return node.nodeId == sunNodeId_;
            }
        );
        if (sunNodeIt != session_.document_.mesh.additionalNodes.end()) {
            preservedSunNode = *sunNodeIt;
            if (sunMaterialIndex_ < session_.document_.mesh.materials.size()) {
                preservedSunMaterial = session_.document_.mesh.materials[sunMaterialIndex_];
            }
        }
    }

    // The CPU import is complete before changing scene data. Existing models,
    // particles, and the optional Sun remain in the scene.
    if (rebuildResources) gpu_.frames.context_->waitIdle();
    editor_.clearSelection();
    session_.simulation_.transforms.clear();
    session_.simulation_.visibility.clear();
    particleDrawRanges_.clear();
    particleVertices_.clear();
    const std::size_t importedVertexCount = importedMesh.vertices.size();
    const std::size_t importedTriangleCount = importedMesh.indices.size() / 3;
    if (preserveSun) {
        removeSunMesh();
    }
    appendImportedModel(
        std::move(importedMesh),
        resolvedPath,
        preferredRootNodeId,
        playerModel,
        rebuildResources
    );
    if (rebuildResources) discoverModelResources();
    if (preserveSun) {
        createSunMesh(&preservedSunNode, &preservedSunMaterial);
    }
    if (rebuildResources) rebuildSceneGeometryResources();

    boundingBoxVertices_.fill(Vertex{});
#ifdef VULKCORE_DESKTOP_EDITOR
    editor_.materialNameMaterialIndex_ = -1;
    editor_.materialTexturePathMaterialIndex_ = -1;
    editor_.materialNormalTexturePathMaterialIndex_ = -1;
    editor_.materialSpecularTexturePathMaterialIndex_ = -1;
#endif
    selectedResourceType_ = ResourceSelectionType::Model;
    selectedResourceMaterialIndex_ = -1;
    resourceImportStatus_ = std::string(playerModel ? "Set player model to " : "Imported ") +
        resolvedPath.filename().string() +
        (playerModel ? " (" : " into the scene (") +
        std::to_string(importedVertexCount) + " vertices, " +
        std::to_string(importedTriangleCount) + " triangles).";
    if (rebuildResources) selectModelResource(resolvedPath);
    return true;
}

void Renderer::createSunMesh(
    const ModelNode* preservedNode,
    const MaterialData* preservedMaterial
) {
    if (sunPresent_) {
        return;
    }

    constexpr std::uint32_t kLatitudeSegments = 24;
    constexpr std::uint32_t kLongitudeSegments = 36;
    constexpr float kSunRadiusInViewport = 0.15f;
    const glm::vec3 sunPositionInViewport(0.82f, 0.78f, 1.08f);
    const float safeModelScale = std::max(modelScale_, std::numeric_limits<float>::epsilon());
    const glm::vec3 center = modelCenter_ + sunPositionInViewport / safeModelScale;
    const float radius = kSunRadiusInViewport / safeModelScale;

    MaterialData material = preservedMaterial != nullptr
        ? *preservedMaterial
        : MaterialData{};
    material.name = "Sun";
    material.baseColor = preservedMaterial != nullptr
        ? material.baseColor
        : glm::vec4(1.0f, 0.55f, 0.06f, 1.0f);
    material.roughness = preservedMaterial != nullptr ? material.roughness : 0.24f;
    material.doubleSided = true;
    material.userCreated = true;
    if (material.shaderConfiguration.shader(ShaderStage::Fragment).empty()) {
        material.shaderConfiguration.shader(ShaderStage::Fragment) = "shader_sun.frag";
    }
    if (preservedMaterial == nullptr) {
        material.emissionColor = glm::vec3(1.0f, 0.22f, 0.015f);
        material.emissionStrength = 3.5f;
    }
    session_.document_.mesh.materials.push_back(std::move(material));
    sunMaterialIndex_ = static_cast<std::uint32_t>(session_.document_.mesh.materials.size() - 1);

    const std::uint32_t sunNodeId = kSunSceneNodeId;
    const std::uint32_t firstIndex = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    const std::uint32_t vertexStart = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const float pi = std::acos(-1.0f);

    session_.document_.mesh.vertices.reserve(
        session_.document_.mesh.vertices.size() +
        static_cast<std::size_t>(kLatitudeSegments + 1) * (kLongitudeSegments + 1)
    );
    for (std::uint32_t latitude = 0; latitude <= kLatitudeSegments; ++latitude) {
        const float phi = pi * static_cast<float>(latitude) /
            static_cast<float>(kLatitudeSegments);
        const float sinPhi = std::sin(phi);
        const float cosPhi = std::cos(phi);
        for (std::uint32_t longitude = 0; longitude <= kLongitudeSegments; ++longitude) {
            const float theta = 2.0f * pi * static_cast<float>(longitude) /
                static_cast<float>(kLongitudeSegments);
            const glm::vec3 normal(
                sinPhi * std::cos(theta),
                sinPhi * std::sin(theta),
                cosPhi
            );
            const Vertex sunVertex{
                center + normal * radius,
                normal,
                glm::vec2(
                    static_cast<float>(longitude) / static_cast<float>(kLongitudeSegments),
                    static_cast<float>(latitude) / static_cast<float>(kLatitudeSegments)
                ),
                glm::vec4(1.0f)
            };
            session_.document_.mesh.vertices.push_back(sunVertex);
            session_.document_.mesh.bindPoseVertices.push_back(sunVertex);
            session_.document_.mesh.skinSourceVertices.push_back(sunVertex);
        }
    }

    const std::uint32_t rowSize = kLongitudeSegments + 1;
    for (std::uint32_t latitude = 0; latitude < kLatitudeSegments; ++latitude) {
        for (std::uint32_t longitude = 0; longitude < kLongitudeSegments; ++longitude) {
            const std::uint32_t first = vertexStart + latitude * rowSize + longitude;
            const std::uint32_t second = first + rowSize;
            session_.document_.mesh.indices.insert(
                session_.document_.mesh.indices.end(),
                {first, second, first + 1, second, second + 1, first + 1}
            );
        }
    }

    const std::uint32_t indexCount = static_cast<std::uint32_t>(
        session_.document_.mesh.indices.size() - firstIndex
    );
    const std::uint32_t partIndex = static_cast<std::uint32_t>(session_.document_.mesh.parts.size());
    session_.document_.mesh.parts.push_back({firstIndex, indexCount, sunMaterialIndex_, sunNodeId});

    ModelNode sunNode = preservedNode != nullptr ? *preservedNode : ModelNode{};
    sunNode.name = "Sun";
    sunNode.nodeId = sunNodeId;
    sunNode.objectType = SceneObjectType::ImportedMesh;
    sunNode.meshCount = 1;
    sunNode.globalTransform = glm::translate(glm::mat4(1.0f), center);
    sunNode.meshPartIndices.clear();
    sunNode.meshPartIndices.push_back(partIndex);
    sunNode.hasBounds = true;
    sunNode.boundsMinimum = center - glm::vec3(radius);
    sunNode.boundsMaximum = center + glm::vec3(radius);
    sunNode.materialOverride = static_cast<std::int32_t>(sunMaterialIndex_);
    session_.document_.mesh.additionalNodes.push_back(std::move(sunNode));
    sunNodeId_ = sunNodeId;
    sunPartIndex_ = partIndex;
    sunVertexStart_ = vertexStart;
    sunIndexStart_ = firstIndex;
    sunPresent_ = true;
    session_.document_.removed.erase(sunNodeId_);
}

void Renderer::removeSunMesh() {
    if (!sunPresent_) {
        return;
    }

    const std::uint32_t removedNodeId = sunNodeId_;
    const std::uint32_t removedMaterialIndex = sunMaterialIndex_;
    if (sunPartIndex_ < session_.document_.mesh.parts.size() &&
        session_.document_.mesh.parts[sunPartIndex_].nodeId == removedNodeId) {
        const MeshPart& sunPart = session_.document_.mesh.parts[sunPartIndex_];
        if (sunVertexStart_ <= session_.document_.mesh.vertices.size() &&
            sunIndexStart_ <= session_.document_.mesh.indices.size() &&
            sunPart.firstIndex + sunPart.indexCount == session_.document_.mesh.indices.size()) {
            session_.document_.mesh.vertices.resize(sunVertexStart_);
            session_.document_.mesh.bindPoseVertices.resize(sunVertexStart_);
            session_.document_.mesh.skinSourceVertices.resize(sunVertexStart_);
            session_.document_.mesh.indices.resize(sunIndexStart_);
        }
        session_.document_.mesh.parts.erase(session_.document_.mesh.parts.begin() + sunPartIndex_);
        for (ModelNode& node : session_.document_.mesh.additionalNodes) {
            std::vector<std::uint32_t> adjustedParts;
            adjustedParts.reserve(node.meshPartIndices.size());
            for (const std::uint32_t partIndex : node.meshPartIndices) {
                if (partIndex == sunPartIndex_) {
                    continue;
                }
                adjustedParts.push_back(
                    partIndex > sunPartIndex_ ? partIndex - 1 : partIndex
                );
            }
            node.meshPartIndices = std::move(adjustedParts);
        }
    }

    const auto materialIsUsed = [this, removedMaterialIndex]() {
        if (std::any_of(
                session_.document_.mesh.parts.begin(),
                session_.document_.mesh.parts.end(),
                [removedMaterialIndex](const MeshPart& part) {
                    return part.materialIndex == removedMaterialIndex;
                })) {
            return true;
        }
        const auto nodeUsesMaterial = [removedMaterialIndex](const auto& self, const ModelNode& node) {
            if (node.materialOverride == static_cast<std::int32_t>(removedMaterialIndex)) {
                return true;
            }
            return std::any_of(
                node.children.begin(),
                node.children.end(),
                [&self](const ModelNode& child) {
                    return self(self, child);
                }
            );
        };
        if (nodeUsesMaterial(nodeUsesMaterial, session_.document_.mesh.hierarchy)) {
            return true;
        }
        return std::any_of(
            session_.document_.mesh.additionalNodes.begin(),
            session_.document_.mesh.additionalNodes.end(),
            [&nodeUsesMaterial](const ModelNode& node) {
                return nodeUsesMaterial(nodeUsesMaterial, node);
            }
        );
    };
    if (removedMaterialIndex < session_.document_.mesh.materials.size() && !materialIsUsed()) {
        session_.document_.mesh.materials.erase(session_.document_.mesh.materials.begin() + removedMaterialIndex);
        const auto adjustMaterialOverrides = [removedMaterialIndex](
            const auto& self,
            ModelNode& node
        ) -> void {
            if (node.materialOverride > static_cast<std::int32_t>(removedMaterialIndex)) {
                --node.materialOverride;
            }
            for (ModelNode& child : node.children) {
                self(self, child);
            }
        };
        for (MeshPart& part : session_.document_.mesh.parts) {
            if (part.materialIndex > removedMaterialIndex) {
                --part.materialIndex;
            }
        }
        for (auto& model : forestModels_) {
            for (auto& part : model.parts) {
                if (part.materialIndex > removedMaterialIndex) --part.materialIndex;
            }
        }
        adjustMaterialOverrides(adjustMaterialOverrides, session_.document_.mesh.hierarchy);
        for (ModelNode& node : session_.document_.mesh.additionalNodes) {
            adjustMaterialOverrides(adjustMaterialOverrides, node);
        }
    }

    sunNodeId_ = 0;
    sunMaterialIndex_ = 0;
    sunPartIndex_ = 0;
    sunVertexStart_ = 0;
    sunIndexStart_ = 0;
    sunPresent_ = false;
    selectedResourceMaterialIndex_ = -1;
}

void Renderer::rebuildSceneGeometryResources() {
    gpu_.frames.context_->waitIdle();
    clearPlayerAfterimages();
    createVertexBuffer();
    gpu_.commitMesh(session_.document_.mesh.indices);
    rebuildMaterialResources();
}

void Renderer::createVertexBuffer() {
    auto buffers = createVertexBufferSteps();
    while (buffers.advance()) {}
}

SceneLoadTask Renderer::createVertexBufferSteps() {
    for (std::size_t slot = 0; slot < kMaxFramesInFlight; ++slot) {
        gpu_.uploadVertexSlot(slot, session_.document_.mesh.vertices);
        co_yield 0;
    }
    if (mode_ == Mode::Scene) gpu_.prepareSkinning(session_.document_.mesh);
    co_return true;
}

void Renderer::updateGrassCoverage() {
    if (!terrainScene_) return;
    const glm::vec3 center = cameraPosition_ / modelScale_ + modelCenter_;
    if (grassCoverage_.update(*terrainScene_, {center.x, center.z})) {
        ++grassRevision_;
    }
    if (meadowDetailModel_ && meadowDetails_.update(*terrainScene_, {center.x, center.z})) {
        ++meadowDetailRevision_;
    }
}

void Renderer::updateParticleSystems(
    float deltaSeconds,
    const glm::vec3& cameraRight,
    const glm::vec3& cameraUp
) {
    particleVertices_.clear();
    particleDrawRanges_.clear();
    const std::size_t maximumVertices =
        static_cast<std::size_t>(ParticleSystem::kMaximumSupportedParticles) *
        ParticleSystem::kVerticesPerParticle * kMaximumParticleSystems;
    particleVertices_.reserve(maximumVertices + kMoveMarkerVertexCount);

    const auto updateNode = [this, deltaSeconds, &cameraRight, &cameraUp](
                                const auto& self,
                                const ModelNode& node
                            ) -> void {
        if (node.objectType == SceneObjectType::ParticleSystem) {
            const auto systemIt = particleSystems_.find(node.nodeId);
            if (systemIt != particleSystems_.end()) {
                ParticleSystem& system = systemIt->second;
                system.update(deltaSeconds);
                system.buildVertices(cameraRight, cameraUp);

                const std::vector<ParticleVertex>& sourceVertices = system.vertices();
                const std::size_t availableVertices = maximumVertices - particleVertices_.size();
                std::size_t copiedVertexCount = std::min(
                    sourceVertices.size(),
                    availableVertices
                );
                copiedVertexCount -= copiedVertexCount % ParticleSystem::kVerticesPerParticle;
                if (copiedVertexCount > 0 && isSceneNodeRenderEnabled(node.nodeId)) {
                    ParticleDrawRange range;
                    range.nodeId = node.nodeId;
                    range.firstVertex = static_cast<std::uint32_t>(particleVertices_.size());
                    range.vertexCount = static_cast<std::uint32_t>(copiedVertexCount);
                    range.blendMode = system.settings().blendMode;
                    const glm::mat4 objectTransform = particleObjectTransform(node);
                    particleDrawRanges_.push_back(range);
                    particleVertices_.reserve(
                        particleVertices_.size() + copiedVertexCount
                    );
                    for (std::size_t vertexIndex = 0; vertexIndex < copiedVertexCount; ++vertexIndex) {
                        ParticleVertex vertex = sourceVertices[vertexIndex];
                        vertex.position = glm::vec3(
                            objectTransform * glm::vec4(vertex.position, 1.0f)
                        );
                        particleVertices_.push_back(vertex);
                    }
                }
            }
        }
        for (const ModelNode& child : node.children) {
            self(self, child);
        }
    };

    if (!particleSystems_.empty()) {
        updateNode(updateNode, session_.document_.mesh.hierarchy);
        for (const ModelNode& node : session_.document_.mesh.additionalNodes) {
            updateNode(updateNode, node);
        }
    }

    appendEnemyStones(cameraRight, cameraUp, maximumVertices);
    appendMushrooms(cameraRight, cameraUp, maximumVertices);
    appendSwordSparks(maximumVertices);
    appendPlayerMoveMarker(deltaSeconds);
}

void Renderer::appendMushrooms(const glm::vec3& right, const glm::vec3& up, std::size_t limit) {
    // The mushroom bodies are instanced from the scene's mushroom model; this pass
    // only draws the slow aura and spore bursts.
    const auto& world = session_.simulation_;
    const auto first = static_cast<std::uint32_t>(particleVertices_.size());
    const auto vertex = [&](glm::vec3 p, glm::vec4 color, glm::vec2 uv = glm::vec2(.5f)) {
        particleVertices_.push_back({(p - modelCenter_) * modelScale_, uv, color});
    };
    const auto puff = [&](glm::vec3 p, float rx, float ry, glm::vec4 color) {
        const auto x = right * rx, y = up * ry;
        vertex(p-x-y, color, {0,0}); vertex(p+x-y, color, {1,0}); vertex(p+x+y, color, {1,1});
        vertex(p-x-y, color, {0,0}); vertex(p+x+y, color, {1,1}); vertex(p-x+y, color, {0,1});
    };
    const auto ring = [&](glm::vec3 center, float radius, float width, glm::vec4 color) {
        const auto radial = [](int i) {
            const float a = 6.2831853f * i / 24;
            return glm::vec3(std::cos(a), 0, std::sin(a));
        };
        for (int i = 0; i < 24; ++i) {
            const auto a = radial(i), b = radial(i+1);
            const auto p = center + radius * a, q = center + radius * b;
            vertex(p, color); vertex(q, color); vertex(q + b*width, color);
            vertex(p, color); vertex(q + b*width, color); vertex(p + a*width, color);
        }
    };
    if (world.slowSeconds > 0 && particleVertices_.size() + 144 <= limit) {
        const float phase = std::fmod(world.slowSeconds * 1.5f, 1.f);
        ring(playerController_.position() + glm::vec3(0, .1f + .4f * phase, 0),
            .45f, .05f, {.55f, 1.f, .1f, .8f * phase});
    }
    for (const auto& trap : world.mushrooms) {
        if (!trap.blastAge) continue;
        if (particleVertices_.size() + 320 > limit) break;
        const float t = *trap.blastAge / .65f;
        const auto center = trap.foot + glm::vec3(0,.12f,0);
        ring(center, .18f + 1.65f * t, .14f * (1-t), {1.3f,2.f,.2f,1-t});
        for (int i = 0; i < 24; ++i) {
            const float a = i * 2.4f;
            const float r = (.65f + .21f * (i % 6)) * t;
            const float lift = .24f + t * (1.8f + .6f * (i % 5)) - 1.9f * t*t;
            const float size = (i % 3 ? .09f : .52f) * (1 - .6f*t);
            puff(center + glm::vec3(r*std::cos(a), lift, r*std::sin(a)), size, size,
                i % 3 ? glm::vec4(1.4f,2.f,.32f,1-t) : glm::vec4(.34f,.85f,.08f,.65f*(1-t)));
        }
    }
    const auto count = static_cast<std::uint32_t>(particleVertices_.size()) - first;
    if (count) particleDrawRanges_.push_back({std::nullopt, first, count, ParticleSystemSettings::BlendMode::Alpha});
}

void Renderer::appendEnemyStones(const glm::vec3& cameraRight, const glm::vec3& cameraUp,
    std::size_t maximumVertices) {
    // Draw the stone and impact chips in the depth-tested world particle pass.
    const auto first = static_cast<std::uint32_t>(particleVertices_.size());
    for (const auto& instance : session_.document_.mesh.skeletalAnimationInstances) {
        const auto it = session_.simulation_.patrolStates.find(instance.ownerNodeId);
        if (it == session_.simulation_.patrolStates.end() || !it->second.attack) continue;
        const auto& attack = *it->second.attack;
        if (attack.time < StoneAttack::grab || particleVertices_.size() + 36 > maximumVertices) continue;
        auto center = attack.position;
        if (attack.time < StoneAttack::release) {
            const auto hand = boneSocket(session_.document_.mesh, instance, "Weapon_L");
            if (!hand) continue;
            center = glm::vec3(transformForSceneNode(instance.ownerNodeId) * (*hand)[3]);
        }
        const auto vertex = [&](glm::vec2 p, glm::vec4 tint) {
            const auto world = center + cameraRight * p.x + cameraUp * p.y;
            particleVertices_.push_back({(world - modelCenter_) * modelScale_, glm::vec2(0.5f), tint});
        };
        if (attack.impactTime) {
            const float age = (attack.time - *attack.impactTime) / 0.32f;
            if (age >= 1) continue;
            for (int i = 0; i < 12; ++i) {
                const float angle = i * 2.4f;
                const glm::vec2 d(std::cos(angle), std::sin(angle));
                const auto p = d * (0.1f + age * (0.6f + 0.3f * (i % 3))) - glm::vec2(0, age * age * 0.55f);
                const auto w = glm::vec2(-d.y, d.x) * (0.07f * (1 - age));
                const glm::vec4 color(1.f, 0.65f, 0.24f, 1 - age);
                vertex(p - w, color);
                vertex(p + w, color);
                vertex(p + d * (0.28f * (1 - age)), color);
            }
        } else {
            constexpr glm::vec2 rim[] = {{-.29f,.05f},{-.18f,.23f},{.08f,.28f},{.26f,.14f},
                {.31f,-.06f},{.13f,-.24f},{-.12f,-.25f},{-.27f,-.13f}};
            constexpr float light[] = {.26f,.43f,.32f,.16f,.08f,.05f,.09f,.15f};
            for (int i = 0; i < 8; ++i) {
                const glm::vec4 tint(glm::vec3(1.f,.84f,.67f) * light[i], 1.f);
                vertex({-.07f,.06f}, tint);
                vertex(rim[i], tint);
                vertex(rim[(i+1)%8], tint);
            }
        }
    }
    const auto count = static_cast<std::uint32_t>(particleVertices_.size()) - first;
    if (count) particleDrawRanges_.push_back({std::nullopt, first, count, ParticleSystemSettings::BlendMode::Alpha});
}

void Renderer::appendPlayerMoveMarker(float deltaSeconds) {
    if (!playerMoveMarker_ || !terrainScene_) return;
    constexpr float duration = 0.55f;
    auto& marker = *playerMoveMarker_;
    const float progress = marker.age / duration;
    marker.age += deltaSeconds;
    if (progress >= 1.0f) {
        playerMoveMarker_.reset();
        return;
    }

    const auto first = static_cast<std::uint32_t>(particleVertices_.size());
    const float settle = glm::smoothstep(0.0f, 0.36f, progress);
    const float fade = 1.0f - glm::smoothstep(0.38f, 1.0f, progress);
    const glm::vec2 center(marker.position.x, marker.position.z);
    const glm::vec3 sunlight(3.2f, 2.6f, 1.35f);
    const glm::vec3 honey(1.55f, 0.66f, 0.065f);
    const auto vertex = [&](glm::vec3 p, glm::vec3 color, float opacity) {
        // Constant UV at the sprite center gives full triangle coverage.
        return ParticleVertex{(p - modelCenter_) * modelScale_, glm::vec2(0.5f), {color, opacity}};
    };

    // Three tapered strokes spread over the actual ground, including on slopes.
    const float radius = glm::mix(0.29f, 0.84f, progress * (2.0f - progress));
    const float width = glm::mix(0.095f, 0.035f, progress);
    const float arc = glm::two_pi<float>() / kMoveMarkerStrokes;
    for (std::size_t stroke = 0; stroke < kMoveMarkerStrokes; ++stroke) {
        std::optional<ParticleVertex> inner, outer;
        for (std::size_t i = 0; i <= kMoveMarkerStrokeSegments; ++i) {
            const float t = static_cast<float>(i) / kMoveMarkerStrokeSegments;
            const float angle = arc * (stroke + t * 0.91f) + progress * 0.42f;
            const glm::vec2 dir(std::cos(angle), std::sin(angle));
            const float taper = 4.0f * t * (1.0f - t);
            const auto edge = [&](float offset, glm::vec3 color) -> std::optional<ParticleVertex> {
                const glm::vec2 xz = center + dir * (radius + offset * taper);
                const auto y = terrainScene_->renderedHeightAtWorld(xz);
                if (!y) return std::nullopt;
                return vertex({xz.x, *y + 0.065f, xz.y}, color, fade * (0.45f + 0.55f * taper));
            };
            const auto a = edge(-width, honey);
            const auto b = edge(width, sunlight);
            if (inner && outer && a && b) {
                particleVertices_.insert(particleVertices_.end(), {*inner, *outer, *b, *inner, *b, *a});
            }
            inner = a;
            outer = b;
        }
    }

    // Keep the blade facing the camera. Raise its point only where grass can obscure it.
    const float grass = terrainScene_->grassAtWorld(center).value_or(GrassSample{}).height;
    const float verge = glm::smoothstep(0.6f, 1.2f, terrainScene_->roadInfoAtWorld(center).normalized);
    const float lift = 0.13f + 0.38f * verge * glm::smoothstep(0.0f, 0.3f, grass) + 0.24f * (1.0f - settle);
    const float ground = terrainScene_->renderedHeightAtWorld(center).value_or(marker.position.y);
    const glm::vec3 tip(center.x, ground + lift, center.y);
    const glm::vec3 eye = cameraPosition_ / modelScale_ + modelCenter_;
    // Compensate for perspective at typical click distances without enlarging distant map targets.
    const float scale = glm::clamp(glm::dot(tip - eye, cameraForward_) / 14.0f, 0.55f, 2.5f);

    // Hand-drawn sword in local units, with the point at the origin.
    struct Face {
        glm::vec3 color;
        glm::vec2 a, b, c, d = c;
    };
    constexpr glm::vec3 ink(.032f, .024f, .034f), bronze(.62f, .23f, .042f);
    constexpr glm::vec3 gold(1.85f, .91f, .16f), glint(3.2f, 2.75f, 1.65f);
    constexpr glm::vec3 silver(1.55f, 1.85f, 1.92f), steel(.22f, .42f, .58f);
    constexpr glm::vec3 leather(.36f, .045f, .026f), ruby(1.75f, .13f, .042f);
    static constexpr Face sword[] = {
        // Tapered blade, a warm cutting edge and a broken reflection on the blue bevel.
        {ink, {0,0}, {-11,21}, {-8,22}, {0,7}},
        {ink, {0,0}, {11,21}, {8,22}, {0,7}},
        {ink, {-11,21}, {-12,58}, {-9,58}, {-8,22}},
        {ink, {11,21}, {12,58}, {9,58}, {8,22}},
        {glint, {0,7}, {-8,22}, {-9,58}, {-5,58}},
        {silver, {0,7}, {-5,58}, {1,58}},
        {steel, {0,7}, {8,22}, {8.25f,31}, {.4f,27}},
        {silver, {.4f,27}, {8.25f,31}, {8.4f,37}, {.5f,32}},
        {steel, {.5f,32}, {8.4f,37}, {9,58}, {1,58}},

        // Swept brass crossguard with dark tips and a central garnet.
        {ink, {-12,58}, {-31,51}, {-27,64}, {-12,70}},
        {ink, {12,58}, {31,51}, {27,64}, {12,70}},
        {ink, {-12,58}, {12,58}, {12,70}, {-12,70}},
        {ink, {0,52}, {-12,62}, {0,74}, {12,62}},
        {gold, {-27,55}, {-9,61}, {-9,65}, {-24,62}},
        {glint, {-24,62}, {-9,65}, {-9,68}},
        {gold, {27,55}, {9,61}, {9,65}, {24,62}},
        {glint, {24,62}, {9,65}, {9,68}},
        {gold, {0,55}, {-9,63}, {0,72}, {9,63}},
        {leather, {0,58}, {-5,63}, {0,69}, {5,63}},
        {ruby, {0,60}, {-3,63}, {0,67}, {3,63}},

        // Wrapped grip and faceted pommel.
        {ink, {-6,70}, {6,70}, {6,88}, {-6,88}},
        {leather, {-3,73}, {3,73}, {3,87}, {-3,87}},
        {bronze, {-3,75}, {3,78}, {3,80}, {-3,77}},
        {bronze, {-3,81}, {3,84}, {3,86}, {-3,83}},
        {ink, {-6,86}, {6,86}, {9,94}, {-9,94}},
        {ink, {-9,94}, {0,100}, {9,94}},
        {gold, {-4,89}, {4,89}, {5,93}, {-5,93}},
        {glint, {-5,93}, {0,97}, {5,93}}
    };
    static_assert(std::size(sword) <= kMoveMarkerSwordMaxFaces);
    const float angle = 0.22f * (1.0f - settle);
    const glm::vec3 across = cameraRight_ * std::cos(angle) - cameraUp_ * std::sin(angle);
    const glm::vec3 along = cameraUp_ * std::cos(angle) + cameraRight_ * std::sin(angle);
    for (const auto& face : sword) {
        const auto point = [&](glm::vec2 p) {
            return vertex(tip + (across * p.x + along * p.y) * (scale * .0088f), face.color, fade);
        };
        const auto a = point(face.a), c = point(face.c);
        particleVertices_.insert(particleVertices_.end(), {a, point(face.b), c});
        if (face.c != face.d) particleVertices_.insert(particleVertices_.end(), {a, c, point(face.d)});
    }

    const auto count = static_cast<std::uint32_t>(particleVertices_.size()) - first;
    particleDrawRanges_.push_back({std::nullopt, first, count, ParticleSystemSettings::BlendMode::Alpha});
}

void Renderer::createTornadoPreview() {
    if (session_.document_.removed.contains(kTornadoPreviewNodeId)) {
        return;
    }

    const std::filesystem::path assets = assetsDirectory_.empty()
        ? locateAssetsDirectory()
        : assetsDirectory_;
    const std::filesystem::path meshPath = assets / "models" / "tornado" / "tornado.obj";

    MeshData tornadoMesh;
    try {
        tornadoMesh = loadModelMesh(meshPath);
    } catch (const std::exception& error) {
        std::cerr << "warning: failed to load tornado mesh '"
                  << meshPath.string() << "': " << error.what() << '\n';
        return;
    }
    if (tornadoMesh.vertices.empty() || tornadoMesh.indices.empty()) {
        std::cerr << "warning: tornado mesh contains no renderable triangles\n";
        return;
    }
    if (session_.document_.mesh.vertices.size() > std::numeric_limits<std::uint32_t>::max() -
            tornadoMesh.vertices.size() ||
        session_.document_.mesh.indices.size() > std::numeric_limits<std::uint32_t>::max() -
            tornadoMesh.indices.size()) {
        std::cerr << "warning: tornado mesh exceeds the renderer's 32-bit mesh limits\n";
        return;
    }

    MaterialData tornadoMaterial;
    tornadoMaterial.name = "Tornado VFX (layered energy ribbons)";
    tornadoMaterial.baseColor = glm::vec4(0.68f, 0.82f, 1.0f, 0.94f);
    tornadoMaterial.roughness = 0.18f;
    tornadoMaterial.metallic = 0.0f;
    tornadoMaterial.opacity = 0.96f;
    tornadoMaterial.emissionColor = glm::vec3(0.06f, 0.20f, 0.92f);
    tornadoMaterial.emissionStrength = 3.6f;
    tornadoMaterial.blendMode = MaterialData::BlendMode::Additive;
    tornadoMaterial.depthWrite = false;
    tornadoMaterial.doubleSided = true;
    tornadoMaterial.userCreated = true;
    tornadoMaterial.texturePath = assets / "textures" / "vfx" / "tornado_ribbon.png";
    // The shared material descriptor's normal slot carries a seamless RG
    // flow field. The dedicated shader combines it with the UV-encoded mesh
    // layers instead of treating it as a surface normal map.
    tornadoMaterial.normalTexturePath = assets / "textures" / "vfx" /
        "tornado_distortion.png";
    tornadoMaterial.shaderConfiguration.shader(ShaderStage::Vertex) =
        "shader_tornado.vert";
    tornadoMaterial.shaderConfiguration.shader(ShaderStage::Fragment) =
        "shader_tornado.frag";

    const std::uint32_t vertexOffset = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const std::uint32_t indexOffset = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    const auto materialIndex = static_cast<std::uint32_t>(session_.document_.mesh.materials.size());
    session_.document_.mesh.materials.push_back(std::move(tornadoMaterial));
    session_.document_.mesh.vertices.insert(
        session_.document_.mesh.vertices.end(),
        tornadoMesh.vertices.begin(),
        tornadoMesh.vertices.end()
    );
    session_.document_.mesh.bindPoseVertices.insert(
        session_.document_.mesh.bindPoseVertices.end(),
        tornadoMesh.vertices.begin(),
        tornadoMesh.vertices.end()
    );
    session_.document_.mesh.skinSourceVertices.insert(
        session_.document_.mesh.skinSourceVertices.end(),
        tornadoMesh.vertices.begin(),
        tornadoMesh.vertices.end()
    );
    for (const std::uint32_t index : tornadoMesh.indices) {
        session_.document_.mesh.indices.push_back(index + vertexOffset);
    }

    const auto partIndex = static_cast<std::uint32_t>(session_.document_.mesh.parts.size());
    session_.document_.mesh.parts.push_back({
        indexOffset,
        static_cast<std::uint32_t>(tornadoMesh.indices.size()),
        materialIndex,
        kTornadoPreviewNodeId
    });

    ModelNode tornadoNode;
    tornadoNode.name = "Tornado VFX";
    tornadoNode.nodeId = kTornadoPreviewNodeId;
    tornadoNode.objectType = SceneObjectType::ImportedMesh;
    tornadoNode.meshCount = 1;
    tornadoNode.globalTransform = glm::mat4(1.0f);
    tornadoNode.renderEnabled = true;
    tornadoNode.meshPartIndices.push_back(partIndex);
    tornadoNode.hasBounds = tornadoMesh.hierarchy.hasBounds;
    tornadoNode.boundsMinimum = tornadoMesh.hierarchy.boundsMinimum;
    tornadoNode.boundsMaximum = tornadoMesh.hierarchy.boundsMaximum;
    session_.document_.mesh.additionalNodes.push_back(std::move(tornadoNode));
    // Center the showcase around the normalized model center.
    const glm::vec3 tornadoScale(0.42f, 0.34f, 0.42f);
    const float meshHeight = tornadoMesh.hierarchy.boundsMaximum.y -
        tornadoMesh.hierarchy.boundsMinimum.y;
    tornadoPreviewTransform_ =
        glm::translate(glm::mat4(1.0f),
            modelCenter_ - glm::vec3(0.0f, meshHeight * tornadoScale.y * 0.5f, 0.0f)) *
        glm::scale(glm::mat4(1.0f), tornadoScale);
}

void Renderer::createMaterialTextures() {
    auto task = createMaterialTextureSteps(false);
    while (task.advance()) {}
}

SceneLoadTask Renderer::createMaterialTextureSteps(bool incremental) {
    gpu_.uploads.materialTextures_.resize(session_.document_.mesh.materials.size());
    gpu_.uploads.normalTextures_.resize(session_.document_.mesh.materials.size());
    gpu_.uploads.specularTextures_.resize(session_.document_.mesh.materials.size());
    gpu_.uploads.alphaMaskTextures_.resize(session_.document_.mesh.materials.size());

    const auto materialCount = session_.document_.mesh.materials.size();
    for (std::size_t index = 0; index < materialCount; ++index) {
        const auto& material = session_.document_.mesh.materials[index];
        const std::array<const EmbeddedTextureData*, 4> embedded{
            &material.embeddedTexture, &material.embeddedNormalTexture,
            &material.embeddedSpecularTexture, &material.embeddedAlphaMask
        };
        const std::array<std::filesystem::path, 4> paths{
            material.texturePath, material.normalTexturePath, material.specularTexturePath, {}
        };
        const std::array slots{&gpu_.uploads.materialTextures_[index], &gpu_.uploads.normalTextures_[index],
                               &gpu_.uploads.specularTextures_[index], &gpu_.uploads.alphaMaskTextures_[index]};
        constexpr std::array labels{"base color", "normal", "specular", "alpha mask"};
        // Foliage and weathered stone encode masks and brush channels in RGB.
        const auto& fragment = material.shaderConfiguration.shader(ShaderStage::Fragment);
        const bool linear = fragment == "field_foliage.frag" || fragment == "field_rock.frag" ||
            (terrainMeadowShading_ && fragment == "shader_terrain.frag");
        const std::array colorSpaces{
            linear ? TextureColorSpace::Linear : TextureColorSpace::Srgb,
            TextureColorSpace::Linear,
            TextureColorSpace::Linear,
            TextureColorSpace::Linear
        };
        for (std::size_t slot = 0; slot < slots.size(); ++slot) {
            const auto* source = embedded[slot];
            if (source && source->empty()) source = nullptr;
            if (!source && paths[slot].empty()) {
                slots[slot]->reset();
                continue;
            }
            const TextureColorSpace colorSpace =
                (slot == 0 && source && !source->compressed)
                    ? (source->srgb ? TextureColorSpace::Srgb : TextureColorSpace::Linear)
                    : colorSpaces[slot];
            const auto progress = 16 + static_cast<int>(80 * (index * slots.size() + slot)
                                                       / (materialCount * slots.size()));
            try {
                if (source && !source->compressed) {
                    *slots[slot] = std::make_unique<Texture>(*gpu_.frames.context_, source->data, source->width,
                        source->height, false, colorSpace);
                } else {
                    const auto decodePixels = [&] {
                        return source ? decodeTexturePixels(source->data) : decodeTexturePixels(paths[slot]);
                    };
                    DecodedTexturePixels image;
                    if (incremental) {
                        auto decode = std::async(std::launch::async, decodePixels);
                        while (decode.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                            co_yield progress;
                        }
                        image = decode.get();
                        co_yield progress;
                    } else {
                        image = decodePixels();
                    }
                    *slots[slot] = std::make_unique<Texture>(*gpu_.frames.context_, image, false, colorSpace);
                }
            } catch (const std::exception& error) {
                slots[slot]->reset();
                std::cerr << "warning: failed to load " << labels[slot] << " texture for material "
                          << index << ": " << error.what() << '\n';
            }
            if (incremental) co_yield progress;
        }
    }
    if (incremental) co_yield 96;

    co_return true;
}

void Renderer::createSkyboxTexture() {
    gpu_.uploads.skyboxTexture_.reset();
    if (skyboxTexturePath_.empty()) return;
    try {
        gpu_.uploads.skyboxTexture_ = std::make_unique<Texture>(
            *gpu_.frames.context_,
            skyboxTexturePath_,
            VK_SAMPLER_ADDRESS_MODE_REPEAT,
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
        );
    } catch (const std::exception& error) {
        std::cerr << "warning: failed to load skybox texture '"
                  << skyboxTexturePath_.string() << "': " << error.what() << '\n';
    }
}

void Renderer::applySkyboxTexture(const std::filesystem::path& path) {
    std::unique_ptr<Texture> texture;
    if (!path.empty()) {
        texture = std::make_unique<Texture>(*gpu_.frames.context_, path,
            VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    }
    gpu_.frames.context_->waitIdle();
    gpu_.uploads.skyboxTexture_ = std::move(texture);
    skyboxTexturePath_ = path;
    rebuildMaterialResources();
}

namespace {

// A BNTX array supplies pixels by layer. A terrain pack separately assigns
// those layers to the 8-bit material IDs used by its map samples.
std::map<unsigned, unsigned> readTerrainAlbedoBindings(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open material layer table: " + path.string());

    std::map<unsigned, unsigned> bindings;
    std::string line;
    std::size_t lineNumber = 0;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (const auto comment = line.find('#'); comment != std::string::npos) line.resize(comment);
        std::istringstream row(line);
        row >> std::ws;
        if (row.eof()) continue;

        unsigned id = 0, layer = 0;
        std::string extra;
        if (!(row >> id >> layer) || (row >> extra) || id > 255 || !bindings.emplace(id, layer).second) {
            throw std::runtime_error(path.string() + ":" + std::to_string(lineNumber) +
                ": expected a unique material ID (0–255) followed by a zero-based array layer");
        }
    }
    if (!input.eof()) throw std::runtime_error("failed to read material layer table: " + path.string());
    return bindings;
}

void decodeTerrainAlbedoArchive(const std::filesystem::path& archivePath,
    const std::filesystem::path& tablePath, std::array<int, 256>& albedoLayers,
    DecodedTexturePixels& albedo, TextureColorSpace& colorSpace, std::array<bool, 256>& rockLayers,
    std::array<glm::vec3, 256>& detailMaterials, glm::ivec3& roadMaterialLayers, glm::ivec3& meadowRockLayers,
    std::array<CliffMaterial, 256>& cliffLayers) {
    const SbfresTextureArchive archive(archivePath);
    const auto entries = archive.entries();
    const auto entry = std::find_if(entries.begin(), entries.end(), [](const SbfresTextureInfo& info) {
        return info.name == "MaterialAlb";
    });
    if (entry == entries.end() || entry->layers == 0) {
        throw std::runtime_error("missing MaterialAlb layers in " + archivePath.string());
    }
    const auto index = static_cast<std::size_t>(entry - entries.begin());

    const auto materialLayers = archive.readMaterialLayerIndices(index);
    std::vector<bool> rockSourceLayers(entry->layers);
    std::vector<CliffMaterial> cliffSources(entry->layers);
    std::vector<glm::vec3> habitats(entry->layers, glm::vec3(0.0f));
    int bestDirtSource = -1, bestDirtScore = 0;
    int bestGravelSource = -1, bestGravelScore = 0;
    int bestGrassSource = -1, bestGrassScore = 0;
    glm::ivec3 meadowRockSources(-1);
    std::string bestDirtName, bestGravelName, bestGrassName;
    try {
        const auto materialFiles = archive.readMaterialFileNames(index);
        if (materialFiles.size() == materialLayers.size()) {
            for (std::size_t id = 0; id < materialFiles.size(); ++id) {
                const std::string_view name = materialFiles[id];
                const auto layer = materialLayers[id];
                const bool rock = name.starts_with("Rock_");
                const auto has = [name](std::string_view token) { return name.find(token) != name.npos; };
                const bool bareRock = rock && !has("AndGrass") && !has("Moss");
                const bool beach = name.starts_with("Sand_SandBeach");
                const bool gravel = name.starts_with("Rock_Gravel") || has("Pebbly") ||
                    has("SoilAndStone") || has("MadAndStone") || has("DebriStone");
                rockSourceLayers[layer] = rock;
                cliffSources[layer] = cliffMaterial(name);
                if (name == "Rock_LargeCliff_A") meadowRockSources.x = static_cast<int>(layer);
                if (name == "Rock_LargeCliffAndGrass_A") meadowRockSources.y = static_cast<int>(layer);
                if (name == "Rock_RoughRockMoss_A") meadowRockSources.z = static_cast<int>(layer);
                habitats[layer] = {bareRock || name.starts_with("Snow_"), beach, gravel};

                // Select representative BOTW MaterialAlb layers for road dirt/gravel/grass blending.
                const bool soilPrefix = name.starts_with("Soil_") || name.starts_with("Mad_") ||
                    name.starts_with("Mud_") || name.starts_with("Dirt_") ||
                    (name.starts_with("Sand_") && !has("Beach") && !has("Desert") && !has("White") && !has("Red"));
                if (soilPrefix && !has("Snow") && !has("Ash") && !has("Volcano") &&
                    !has("Poison") && !has("Lava") && !has("Burn") && !has("Swamp")) {
                    int score = 10;
                    if (has("Road") || has("Path")) score += 50;
                    if (has("Soil") && !has("AndStone") && !has("Stone")) score += 35;
                    if (has("Brown") || has("Field") || has("Main") || has("Dry")) score += 12;
                    if (name.starts_with("Soil_") || name.starts_with("Mad_")) score += 10;
                    if (has("AndGrass") || has("Moss")) score -= 8;
                    if (has("AndStone") || has("Stone") || has("Pebbly")) score -= 18;
                    if (has("Dark") || has("Wet")) score -= 4;
                    if (score > bestDirtScore) {
                        bestDirtScore = score;
                        bestDirtSource = static_cast<int>(layer);
                        bestDirtName = std::string(name);
                    }
                }
                if (gravel && !has("Snow") && !has("Volcano") && !has("Ash") && !has("Burn")) {
                    int score = 10;
                    if (has("SoilAndStone")) score += 30;
                    else if (has("MadAndStone")) score += 25;
                    else if (has("Pebbly")) score += 20;
                    else if (name.starts_with("Rock_Gravel")) score += 15;
                    if (has("Field") || has("Main")) score += 6;
                    if (score > bestGravelScore) {
                        bestGravelScore = score;
                        bestGravelSource = static_cast<int>(layer);
                        bestGravelName = std::string(name);
                    }
                }
                const bool grassPrefix = name.starts_with("Grass_") || name.starts_with("Lawn_") ||
                    name.starts_with("Glass_") || has("GreenLawn") || has("Lawn");
                if (grassPrefix && !has("Snow") && !has("Burn") && !has("Wither") &&
                    !has("Dead") && !has("Volcano") && !has("Ash") && !has("Cliff")) {
                    int score = 10;
                    if (name.starts_with("Grass_") || name.starts_with("Lawn_")) score += 12;
                    if (has("Normal") || has("Field") || has("Plain") || has("Lawn") || has("Green")) score += 20;
                    if (has("AndStone") || has("AndRock") || has("Soil")) score -= 10;
                    if (has("Dark") || has("Swamp") || has("Yellow")) score -= 5;
                    if (score > bestGrassScore) {
                        bestGrassScore = score;
                        bestGrassSource = static_cast<int>(layer);
                        bestGrassName = std::string(name);
                    }
                }
            }
        }
    } catch (const std::exception& error) {
        std::cerr << "warning: skipped surface classification for " << archivePath << ": " << error.what() << '\n';
    }
    std::map<unsigned, unsigned> sourceLayers;
    for (unsigned id = 0; id < materialLayers.size(); ++id) {
        sourceLayers.emplace(id, materialLayers[id]);
    }
    if (std::filesystem::exists(tablePath)) {
        for (const auto& [id, layer] : readTerrainAlbedoBindings(tablePath)) {
            if (layer >= entry->layers) {
                throw std::runtime_error("MaterialAlb layer " + std::to_string(layer) + " for material ID " +
                    std::to_string(id) + " exceeds the array in " + archivePath.string());
            }
            sourceLayers[id] = layer;
        }
    }

    if (sourceLayers.empty()) {
        throw std::runtime_error("missing MaterialAlb array_index and explicit material layer bindings in " +
            archivePath.string());
    }

    std::map<unsigned, unsigned> uploadedLayers;
    for (const auto& [id, layer] : sourceLayers) uploadedLayers.try_emplace(layer, 0);
    albedo.width = entry->width;
    albedo.height = entry->height;
    for (auto& [layer, arrayIndex] : uploadedLayers) {
        auto pixels = archive.decodeLayer(index, layer);
        if (albedo.layers == 0) {
            const auto layerBytes = pixels.data.size();
            if (uploadedLayers.size() > albedo.rgba.max_size() / layerBytes) {
                throw std::runtime_error("decoded MaterialAlb array is too large");
            }
            albedo.rgba.reserve(layerBytes * uploadedLayers.size());
            colorSpace = pixels.srgb ? TextureColorSpace::Srgb : TextureColorSpace::Linear;
        }
        albedo.rgba.insert(albedo.rgba.end(), pixels.data.begin(), pixels.data.end());
        arrayIndex = albedo.layers++;
        rockLayers[arrayIndex] = rockSourceLayers[layer];
        cliffLayers[arrayIndex] = cliffSources[layer];
    }
    for (const auto& [id, layer] : sourceLayers) {
        albedoLayers[id] = static_cast<int>(uploadedLayers.at(layer));
        detailMaterials[id] = habitats[layer];
    }
    const auto resolveLayer = [&](int sourceLayer) {
        if (sourceLayer < 0) return -1;
        const auto found = uploadedLayers.find(static_cast<unsigned>(sourceLayer));
        return found != uploadedLayers.end() ? static_cast<int>(found->second) : -1;
    };
    roadMaterialLayers = {
        resolveLayer(bestDirtSource),
        resolveLayer(bestGravelSource),
        resolveLayer(bestGrassSource)
    };
    meadowRockLayers = {
        resolveLayer(meadowRockSources.x),
        resolveLayer(meadowRockSources.y),
        resolveLayer(meadowRockSources.z)
    };
    std::cerr << "Terrain albedo: " << albedo.layers << '/' << entry->layers << " MaterialAlb layers from "
              << archivePath.string() << '\n';
    std::cerr << "Terrain road layers: dirt=" << (bestDirtName.empty() ? "none" : bestDirtName)
              << '(' << roadMaterialLayers.x << ") gravel="
              << (bestGravelName.empty() ? "none" : bestGravelName)
              << '(' << roadMaterialLayers.y << ") grass="
              << (bestGrassName.empty() ? "none" : bestGrassName)
              << '(' << roadMaterialLayers.z << ")\n";
}

void decodeTerrainAlbedoPng(const std::filesystem::path& directory, std::array<int, 256>& albedoLayers,
    DecodedTexturePixels& albedo) {
    std::map<unsigned, std::filesystem::path> materials;
    if (std::filesystem::exists(directory)) {
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".png") continue;
            const auto stem = entry.path().stem().string();
            unsigned id = 0;
            const auto [end, error] = std::from_chars(stem.data(), stem.data() + stem.size(), id);
            if (error != std::errc{} || end != stem.data() + stem.size() || id > 255) continue;
            if (!materials.emplace(id, entry.path()).second) {
                throw std::runtime_error("multiple albedo textures for material ID " + std::to_string(id));
            }
        }
    }

    for (const auto& [id, path] : materials) {
        try {
            const auto image = decodeTexturePixels(path);
            if (albedo.layers == 0) {
                albedo.width = image.width;
                albedo.height = image.height;
            }
            if (image.width != albedo.width || image.height != albedo.height) {
                throw std::runtime_error("albedo dimensions differ from the rest of the library");
            }
            albedo.rgba.insert(albedo.rgba.end(), image.rgba.begin(), image.rgba.end());
            albedoLayers[id] = static_cast<int>(albedo.layers++);
        } catch (const std::runtime_error& error) {
            std::cerr << "warning: skipped material texture '" << path.string() << "': " << error.what() << '\n';
        }
    }
}

std::array<glm::vec4, 256> buildTerrainPalette(const DecodedTexturePixels& albedo,
    TextureColorSpace colorSpace, const std::array<bool, 256>& rockLayers) {
    std::array<glm::vec4, 256> palette{};
    palette.fill(glm::vec4(0.0f));
    std::array<double, 256> linear{};
    for (std::size_t i = 0; i < linear.size(); ++i) {
        const double value = static_cast<double>(i) / 255.0;
        linear[i] = colorSpace == TextureColorSpace::Linear ? value :
            (value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4));
    }
    const auto pixelCount = static_cast<std::size_t>(albedo.width) * albedo.height;
    for (std::size_t layer = 0; layer < albedo.layers; ++layer) {
        const auto* bytes = albedo.rgba.data() + layer * pixelCount * 4;
        glm::dvec3 sum(0.0);
        for (std::size_t i = 0; i < pixelCount; ++i) {
            sum += glm::dvec3(linear[bytes[4 * i]], linear[bytes[4 * i + 1]], linear[bytes[4 * i + 2]]);
        }
        palette[layer] = glm::vec4(glm::vec3(sum / static_cast<double>(pixelCount)), rockLayers[layer] ? 1.0f : 0.0f);
    }
    return palette;
}

} // namespace

Renderer::TerrainMaterialImages Renderer::decodeTerrainMaterials(const TerrainScene& terrain,
    const std::filesystem::path& terrainRoot, const std::atomic<bool>* cancelled) {
    std::array<int, 256> albedoLayers;
    albedoLayers.fill(-1);
    TerrainMaterialImages images;
    images.albedo.layers = 0;
    std::array<bool, 256> rockLayers{};
    std::array<CliffMaterial, 256> cliffLayers{};
    if (terrain.materialTileCount() != 0) {
        const auto source = terrainRoot / "source";
        const auto archive = source / "Terrain.Tex.sbfres";
        const auto table = source / "material-albedo-layers.txt";
        if (std::filesystem::exists(archive) || std::filesystem::exists(table)) {
            decodeTerrainAlbedoArchive(archive, table, albedoLayers, images.albedo, images.albedoColorSpace,
                rockLayers, images.detailMaterials, images.roadMaterialLayers, images.meadowRockLayers, cliffLayers);
        } else {
            decodeTerrainAlbedoPng(terrainRoot / "materials", albedoLayers, images.albedo);
        }
    }
    auto layers = terrain.buildMaterialLayers(albedoLayers);
    if (layers.count != 0 && (!cancelled || !cancelled->load(std::memory_order_relaxed))) {
        auto macro = terrain.bakeMacroAlbedo(layers,
            buildTerrainPalette(images.albedo, images.albedoColorSpace, rockLayers), cancelled);
        images.macroAlbedo = {std::move(macro.pixels), macro.width, macro.height, 1};
        images.rockCoverage = {std::move(macro.rockCoverage), macro.width, macro.height, 1};
        encodeCliffMaterials(layers.pixels, cliffLayers);
    }
    images.maps = {std::move(layers.pixels), kTerrainMaterialPaddedResolution,
        kTerrainMaterialPaddedResolution, layers.count};
    images.layerForTile = std::move(layers.layerForTile);
    images.missingIds = std::move(layers.missingIds);
    return images;
}

std::optional<Renderer::TerrainWaterImages> Renderer::decodeTerrainWater(const std::filesystem::path& terrainRoot) {
    const auto path = terrainRoot / "source" / "Terrain.Tex.sbfres";
    if (!std::filesystem::exists(path)) return std::nullopt;
    const SbfresTextureArchive archive(path);
    const auto entries = archive.entries();
    constexpr std::uint32_t layers = 8;
    const auto indexOf = [&](std::string_view name, std::uint32_t width, std::uint32_t height) {
        const auto entry = std::find_if(entries.begin(), entries.end(),
            [name](const SbfresTextureInfo& info) { return info.name == name; });
        if (entry == entries.end() || entry->layers != layers ||
            entry->width != width || entry->height != height) {
            throw std::runtime_error("unexpected terrain water texture layout: " + std::string(name));
        }
        return static_cast<std::size_t>(entry - entries.begin());
    };

    constexpr std::uint32_t waveSize = 512;
    const auto palette = indexOf("WaterAlb", 7, 1);
    const auto normal = indexOf("WaterNrm", waveSize, waveSize);
    const auto emission = indexOf("WaterEmm", waveSize, waveSize);
    TerrainWaterImages images{{{}, 7, 1, layers}, {{}, waveSize, waveSize, layers}};
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
        const auto colors = archive.decodeLayer(palette, layer);
        images.palette.rgba.insert(images.palette.rgba.end(), colors.data.begin(), colors.data.end());
        auto waves = archive.decodeLayer(normal, layer);
        const auto highlights = archive.decodeLayer(emission, layer);
        // BC5 provides normal XY. Reuse the two free channels for the BC4 mask.
        for (std::size_t i = 0; i < waves.data.size(); i += 4) {
            waves.data[i + 2] = highlights.data[i];
            waves.data[i + 3] = 255;
        }
        images.waves.rgba.insert(images.waves.rgba.end(), waves.data.begin(), waves.data.end());
    }
    return images;
}

std::optional<Renderer::TerrainGrassImages> Renderer::decodeTerrainGrass(
    const std::filesystem::path& terrainRoot, bool terrainDetails
) {
    const auto source = terrainRoot / "source";
    const auto model = source / "Terrain.sbfres";
    const auto textures = source / "Terrain.Tex.sbfres";
    // Legacy terrain packs still load. Only archive-backed grass is drawn.
    if (!std::filesystem::exists(model) && !std::filesystem::exists(textures)) return std::nullopt;
    SbfresTextureArchive archive;
    // Open the model/texture pair with the existing BFRES loader. The terrain
    // grid and blade mesh use VulkCore geometry, not the source draw proxies.
    loadSbfresMesh(model, textures, {}, false, &archive);
    const auto entryIndex = [&](std::string_view name) {
        const auto entries = archive.entries();
        const auto entry = std::find_if(entries.begin(), entries.end(),
            [name](const SbfresTextureInfo& info) { return info.name == name; });
        if (entry == entries.end()) throw std::runtime_error("missing BFRES texture " + std::string(name));
        return static_cast<std::size_t>(entry - entries.begin());
    };
    const auto decode = [&](std::string_view name, std::uint32_t count = 1) {
        constexpr std::uint32_t layer = 0;
        const auto index = entryIndex(name);
        auto image = archive.decodeLayer(index, layer);
        for (std::uint32_t n = 1; n < count; ++n) {
            auto next = archive.decodeLayer(index, layer + n);
            image.data.insert(image.data.end(), next.data.begin(), next.data.end());
        }
        return image;
    };
    TerrainGrassImages images;
    images.images = {
        decode("GrassAlb"),
        kGrassCrossCardsEnabled ? decode("GrassCrossAlb", 2) : EmbeddedTextureData{},
        decode("GrassSpm")
    };
    auto coverage = archive.decodeLayer(entryIndex("GrassCoverAlb"), 0);
    std::vector<std::uint8_t> red(coverage.data.size() / 4);
    for (std::size_t i = 0; i < red.size(); ++i) red[i] = coverage.data[i * 4];
    images.coverMask = GrassCoverMask(coverage.width, coverage.height, std::move(red));
    if (terrainDetails) {
        struct DetailGroup {
            const char* name;
            TerrainDetailVariant variant;
        };
        using Shape = TerrainDetailShape;
        using Habitat = TerrainDetailHabitat;
        constexpr std::array groups{
            DetailGroup{"FlowerCrossAlb", {Shape::Upright, 0.46f, 0.27f, Habitat::Meadow}},
            DetailGroup{"FlowerLongAlb", {Shape::Upright, 0.17f, 0.69f, Habitat::Meadow}},
            DetailGroup{"FlowerNormalAlb", {Shape::Upright, 0.30f, 0.41f, Habitat::Meadow}},
            DetailGroup{"FlowerPetalAlb", {Shape::Petal, 0.17f, 0.30f, Habitat::Meadow}},
            DetailGroup{"FlowerFallenLeavesAlb", {Shape::Ground, 0.20f, 0.20f, Habitat::LeafLitter}},
            DetailGroup{"FlowerStoneAlb", {Shape::Stone, 0.23f, 0.23f, Habitat::Gravel}},
            DetailGroup{"FlowerShellAlb", {Shape::Ground, 0.14f, 0.14f, Habitat::Shell}},
            DetailGroup{"FlowerChipsAlb", {Shape::Ground, 0.21f, 0.24f, Habitat::Wood}}
        };
        constexpr std::uint32_t layerSize = 128;
        images.details = {{}, layerSize, layerSize, 0};
        for (const auto& group : groups) {
            try {
                const auto index = entryIndex(group.name);
                const auto layers = archive.readMaterialLayerIndices(index);
                const auto names = archive.readMaterialFileNames(index);
                const auto count = layers.empty() ? archive.entries()[index].layers : layers.size();
                for (std::uint32_t id = 0; id < count; ++id) {
                    if (images.detailVariants.size() >= 256) {
                        throw std::runtime_error("terrain detail array exceeds 256 layers");
                    }
                    const auto image = archive.decodeLayer(index, layers.empty() ? id : layers[id]);
                    const auto first = images.details.rgba.size();
                    images.details.rgba.resize(first + layerSize * layerSize * 4);
                    for (std::uint32_t y = 0; y < layerSize; ++y) {
                        const auto sy = y * image.height / layerSize;
                        for (std::uint32_t x = 0; x < layerSize; ++x) {
                            const auto sx = x * image.width / layerSize;
                            const auto sourcePixel = (static_cast<std::size_t>(sy) * image.width + sx) * 4;
                            const auto target = first + (y * layerSize + x) * 4;
                            std::copy_n(image.data.data() + sourcePixel, 4, images.details.rgba.data() + target);
                        }
                    }
                    auto variant = group.variant;
                    if (id < names.size()) {
                        const std::string_view name = names[id];
                        if (name.starts_with("FlowerNormal_Beach") || name == "FlowerPetal_WetLeaf") {
                            variant.habitat = Habitat::ShorePlant;
                        }
                    }
                    images.detailVariants.push_back(variant);
                }
            } catch (const std::exception& error) {
                if (!images.detailWarning.empty()) images.detailWarning += ", ";
                images.detailWarning += error.what();
            }
        }
        images.details.layers = static_cast<std::uint32_t>(images.detailVariants.size());
    }
    return images;
}

SceneLoadTask Renderer::uploadTerrainGrass(TerrainGrassImages images) {
    constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    UploadCache::TerrainGrassResources resources;
    const std::array targets{&resources.bladeAlbedo, &resources.crossAlbedo, &resources.specular};
    for (std::size_t i = 0; i < targets.size(); ++i) {
        if constexpr (!kGrassCrossCardsEnabled) {
            if (i == 1) continue;
        }
        auto& image = images.images[i];
        if (image.empty()) continue; // Meadow tufts need just the linear cover texture.
        const std::uint32_t layers = i == 1 ? 2 : 1;
        *targets[i] = std::make_unique<Texture>(*gpu_.frames.context_, image.data, image.width, image.height,
            layers > 1, image.srgb ? TextureColorSpace::Srgb : TextureColorSpace::Linear, layers, clamp);
        image = {};
        co_yield static_cast<int>(i + 1);
    }
    if (!images.groundCover.rgba.empty()) {
        try {
            resources.groundCover = std::make_unique<Texture>(*gpu_.frames.context_, images.groundCover, false,
                TextureColorSpace::Srgb, clamp, clamp);
        } catch (const std::exception& error) {
            std::cerr << "warning: terrain grass ground cover upload failed: " << error.what() << '\n';
        }
    }
    if (!images.details.rgba.empty()) {
        try {
            resources.details = std::make_unique<Texture>(*gpu_.frames.context_, images.details, true,
                TextureColorSpace::Srgb, clamp, clamp);
            grassCoverage_.setTerrainDetails(std::move(images.detailVariants));
            std::cerr << "Terrain details: " << images.details.layers << " texture layers\n";
        } catch (const std::exception& error) {
            std::cerr << "warning: terrain detail textures upload failed: " << error.what() << '\n';
        }
    }
    grassCoverage_.setCoverMask(std::move(images.coverMask));
    gpu_.uploads.terrainGrass_ = std::move(resources);
    co_return true;
}

void Renderer::createParticleTextures() {
    gpu_.uploads.particleTextures_.clear();
    for (const auto& [nodeId, system] : particleSystems_) {
        const std::filesystem::path& texturePath = system.settings().texturePath;
        if (texturePath.empty()) {
            continue;
        }
        try {
            gpu_.uploads.particleTextures_.emplace(
                nodeId,
                std::make_unique<Texture>(*gpu_.frames.context_, texturePath)
            );
        } catch (const std::exception& error) {
            std::cerr << "warning: failed to load particle texture for node "
                      << nodeId << ": " << error.what() << '\n';
        }
    }
}

void Renderer::loadParticleTexture(std::uint32_t nodeId) {
    const auto systemIt = particleSystems_.find(nodeId);
    if (systemIt == particleSystems_.end()) {
        return;
    }

    gpu_.frames.context_->waitIdle();
    gpu_.uploads.particleTextures_.erase(nodeId);
    const std::filesystem::path& texturePath = systemIt->second.settings().texturePath;
    if (!texturePath.empty()) {
        try {
            gpu_.uploads.particleTextures_.emplace(
                nodeId,
                std::make_unique<Texture>(*gpu_.frames.context_, texturePath)
            );
        } catch (const std::exception& error) {
            std::cerr << "warning: failed to load particle texture for node "
                      << nodeId << ": " << error.what() << '\n';
        }
    }
    gpu_.updateParticleTextureDescriptors(nodeId);
}

void Renderer::rebuildMaterialResources() {
    gpu_.clearMaterialResources();
    createMaterialTextures();
    bindSceneMaterials();
}

void Renderer::bindSceneMaterials() {
    if (!gpu_.uploads.skyCloudFields_) {
        const auto cloudPath = (assetsDirectory_.empty() ? locateAssetsDirectory() : assetsDirectory_) /
            "textures" / "sky_cloud_fields.png";
        try {
            gpu_.uploads.skyCloudFields_ = std::make_unique<Texture>(*gpu_.frames.context_, cloudPath,
                VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_REPEAT, TextureColorSpace::Linear);
        } catch (const std::exception& error) {
            std::cerr << "warning: failed to load cloud texture '" << cloudPath.string()
                      << "': " << error.what() << '\n';
        }
    }
    gpu_.createDescriptorPool(session_.document_.mesh.materials.size(), kMaximumParticleSystems);
    gpu_.createDescriptorSets(session_.document_.mesh.materials);
    for (const auto& [nodeId, system] : particleSystems_) {
        (void)system;
        gpu_.createParticleDescriptorSets(nodeId);
    }
}

void Renderer::updateCameraBasis() {
    constexpr float kMinimumBasisLength = 0.0001f;
    const float kMinimumCameraDistance = effectCamera_
        ? std::min(0.05f, modelScale_ * 0.0001f)
        : (playerController_.active() || terrainEditorActive()
            ? std::max(0.00001f, modelScale_ * 0.02f) : 0.05f);
    glm::vec3 targetDelta = cameraTarget_ - cameraPosition_;
    if (glm::length(targetDelta) < kMinimumCameraDistance) {
        cameraPosition_ = cameraTarget_ + glm::vec3(0.0f, 0.0f, 4.0f);
        targetDelta = cameraTarget_ - cameraPosition_;
        cameraBasisInitialized_ = false;
    }

    cameraForward_ = glm::normalize(targetDelta);

    if (!cameraBasisInitialized_) {
        const glm::vec3 worldUp = terrainEditorActive() ? glm::vec3(0.0f, 1.0f, 0.0f) :
            (effectCamera_ ? effectCamera_->up :
                (authoredView_.enabled ? authoredView_.up :
                    (playerController_.active() ? glm::vec3(0.0f, 1.0f, 0.0f) : kDefaultSceneUp)));
        // At the exact pole the position alone does not define camera roll,
        // so retain the historical front-view orientation as the initial one.
        glm::vec3 initialUp = worldUp -
            cameraForward_ * glm::dot(worldUp, cameraForward_);
        if (glm::length(initialUp) < kMinimumBasisLength) {
            const glm::vec3 fallback = std::abs(cameraForward_.y) < 0.9f
                ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
            initialUp = fallback - cameraForward_ * glm::dot(fallback, cameraForward_);
        }
        cameraUp_ = glm::normalize(initialUp);
        cameraBasisInitialized_ = true;
    } else {
        // Keep the previous roll and project the previous up direction onto
        // the new view plane. This makes camera position edits continuous,
        // including when the view crosses the old 0.99 threshold.
        glm::vec3 continuousUp = cameraUp_ -
            cameraForward_ * glm::dot(cameraUp_, cameraForward_);
        if (glm::length(continuousUp) < kMinimumBasisLength) {
            // If the previous up direction is parallel to the new forward
            // direction, the previous right direction is still a valid
            // continuous reference for the new camera roll.
            continuousUp = cameraRight_ -
                cameraForward_ * glm::dot(cameraRight_, cameraForward_);
        }
        if (glm::length(continuousUp) < kMinimumBasisLength) {
            // Defensive fallback for a discontinuous external camera jump.
            const glm::vec3 worldUp = playerController_.active()
                ? glm::vec3(0.0f, 1.0f, 0.0f)
                : kDefaultSceneUp;
            continuousUp = worldUp -
                cameraForward_ * glm::dot(worldUp, cameraForward_);
        }
        cameraUp_ = glm::normalize(continuousUp);
    }

    cameraRight_ = glm::normalize(glm::cross(cameraForward_, cameraUp_));
    cameraUp_ = glm::normalize(glm::cross(cameraRight_, cameraForward_));
}

std::optional<glm::mat4> Renderer::buildCamera(UniformBufferObject& ubo) {
    const auto now = std::chrono::steady_clock::now();
    const float elapsedSeconds = std::chrono::duration<float>(now - startTime_).count();

    // Keep the imported scene centered and normalized. Per-node transforms
    // are supplied through the draw push constants, after an object has been
    // selected in the hierarchy.
    const glm::mat4 modelNormalization =
        glm::scale(
            glm::mat4(1.0f),
            glm::vec3(modelScale_)
        ) *
        glm::translate(glm::mat4(1.0f), -modelCenter_);

    ubo.model = modelNormalization;
    const float weatherTime = fixedFrameOutput_.empty() ? elapsedSeconds : transitionPlayer_.flowTime;
    ubo.time = glm::vec4(weatherTime, transitionPlayer_.flowTime, hdrSettings_.exposure, weatherTime);
    ubo.view = glm::lookAt(cameraPosition_, cameraTarget_, cameraUp_);

    const VkExtent2D extent = gpu_.frames.swapChain_->extent();
    if (extent.height == 0) {
        return std::nullopt;
    }
    ubo.viewport = glm::vec4(
        static_cast<float>(extent.width),
        static_cast<float>(extent.height),
        1.0f / static_cast<float>(extent.width),
        1.0f / static_cast<float>(extent.height)
    );
    const float nearPlane = playerController_.active() || terrainEditorActive()
        ? std::max(0.00001f, modelScale_ * 0.02f)
        : 0.01f;
#ifdef VULKCORE_OHOS
    constexpr bool coverReferenceViewport = true;
#else
    constexpr bool coverReferenceViewport = false;
#endif
    const float aspect = static_cast<float>(extent.width) / extent.height;
    const bool playerView = playerController_.active() && !terrainEditorActive();
    const float verticalFov = playerView ? kPlayerSceneVerticalFov : kDefaultSceneVerticalFov;
    ubo.projection = sceneProjection(
        aspect,
        nearPlane,
        100.0f,
        coverReferenceViewport,
        verticalFov
    );
    if (playerView && !(terrainScene_ && terrainScene_->isMeadow())) {
        // Widen the horizontal frustum by 10% at the selected vertical FOV.
        ubo.projection[0][0] /= kPlayerHorizontalFovScale;
    }

    if (authoredView_.enabled) {
        const float zoom = authoredView_.minimumAspect > 0.0f
            ? std::min(1.0f, aspect / authoredView_.minimumAspect) : 1.0f;
        const float fov = transitionSettings_.enabled ? transitionCameraFov_ : authoredView_.fov;
        ubo.projection = glm::perspectiveRH_ZO(
            2.0f * std::atan(std::tan(glm::radians(fov) * 0.5f) / zoom), aspect, nearPlane, 100.0f
        );
        ubo.projection[1][1] *= -1.0f;
    }

    if (effectCamera_ && !terrainEditorActive()) {
        glm::vec4 area{0.0f, 0.0f, 1.0f, 1.0f};
#ifdef VULKCORE_DESKTOP_EDITOR
        if (toolUiVisible() && fixedFrameOutput_.empty()) {
            const auto* viewport = ImGui::GetMainViewport();
            const auto& rect = editor_.sceneEditorViewport_;
            if (rect.z > rect.x && rect.w > rect.y && viewport->Size.x > 0 && viewport->Size.y > 0) {
                const glm::vec4 origin(viewport->Pos.x, viewport->Pos.y, viewport->Pos.x, viewport->Pos.y);
                const glm::vec4 size(viewport->Size.x, viewport->Size.y, viewport->Size.x, viewport->Size.y);
                area = glm::clamp((rect - origin) / size, 0.0f, 1.0f);
            }
        }
#endif
        const float distance = glm::distance(cameraPosition_, cameraTarget_);
        ubo.projection = fittedSceneProjection(effectCamera_->fov, effectCamera_->aspect, aspect, area,
            std::min(nearPlane, distance * 0.01f), std::max(100.0f, distance * 8.0f));
    }

#ifdef VULKCORE_DESKTOP_EDITOR
    if (terrainEditorActive() && editor_.terrainEditorTopDown_) {
        const float halfHeight = editor_.terrainEditorCamera_->distance * modelScale_ * 0.42f;
        const float halfWidth = halfHeight * aspect;
        ubo.projection = glm::orthoRH_ZO(-halfWidth, halfWidth, -halfHeight, halfHeight, nearPlane, 100.0f);
        ubo.projection[1][1] *= -1.0f;
    }
#endif

    if (playerView && !effectCamera_ && !editor_.sceneEditMode_) applySwordKick(ubo);
    const glm::vec3 normalizedSunDirection = glm::length(sunLightDirection_) < 0.001f
        ? glm::vec3(0.45f, 0.55f, 0.75f)
        : glm::normalize(sunLightDirection_);
    ubo.ambientLight = glm::vec4(
        glm::clamp(ambientLightColor_, glm::vec3(0.0f), glm::vec3(1.0f)),
        std::clamp(ambientLightIntensity_, 0.0f, 4.0f)
    );
    ubo.sunLightDirection = glm::vec4(
        normalizedSunDirection,
        std::clamp(sunLightIntensity_, 0.0f, 4.0f)
    );
    ubo.sunLightColor = glm::vec4(
        glm::clamp(sunLightColor_, glm::vec3(0.0f), glm::vec3(1.0f)),
        1.0f
    );
    ubo.cameraPosition = glm::vec4(cameraPosition_, modelScale_);
    ubo.grassBladeWidthRange = glm::vec4(grassGrowth_.minimumBladeWidth, grassGrowth_.maximumBladeWidth, 0.0f, 0.0f);
    ubo.terrainStyle = glm::vec4(0);
    if (terrainScene_ && terrainScene_->isMeadow()) {
        const auto& recipe = *terrainScene_->meadow();
        ubo.terrainStyle = {1.0f, recipe.hillHeight / 8.5f, (recipe.trailWidth - 2.65f) / 6.0f,
                            terrainScene_->boundsMaximum().x};
        // Approximate each central canopy by its light shaft volume.
        for (size_t i = 0; i < std::size(MeadowTrees::clearingTrees); ++i) {
            const auto& tree = MeadowTrees::clearingTrees[i];
            const auto shape = MeadowTrees::crown(tree);
            ubo.meadowCrowns[i] = {float(tree.x), shape.x, float(tree.z), shape.y};
        }
    } else if (terrainScene_ && terrainMeadowShading_) {
        ubo.terrainStyle.x = -1.0f;
        ubo.terrainStyle.y = grassHeightScale_;
        // Only nearby trees can contribute to the short shaft integral. Keep the
        // closest eight, without sorting or allocating the whole forest per frame.
        const glm::vec3 eye = cameraPosition_ / modelScale_ + modelCenter_;
        std::array<float, 8> distances;
        distances.fill(64.0f * 64.0f);
        auto last = distances.begin();
        for (const auto& crown : terrainCrowns_) {
            const auto delta = glm::vec3(crown) - eye;
            const float d2 = glm::dot(delta, delta);
            if (d2 >= *last) continue;
            ubo.meadowCrowns[last - distances.begin()] = crown;
            *last = d2;
            last = std::max_element(distances.begin(), distances.end());
        }
    }
    if (skyboxEnabled_) {
        ubo.daylight = glm::vec4(1.0f, weatherTime, gpu_.uploads.skyCloudFields_ ? 1.0f : 0.0f, gpu_.uploads.skyboxTexture_ ? 1.0f : 0.0f);
    }
    if (distanceFogSettings_.enabled) {
        const auto& fog = distanceFogSettings_;
        ubo.distanceFogParams = glm::vec4(fog.startDistance, fog.halfDistance, fog.maxOpacity, 1.0f);
        ubo.distanceFogHorizon = glm::vec4(fog.horizonColor, 0.0f);
        ubo.distanceFogUpper = glm::vec4(fog.upperColor, 0.0f);
    }
    const auto& environmentFog = distanceFogSettings_.environment;
    if (environmentFog.enabled) {
        ubo.environmentFogRanges = glm::vec4(environmentFog.startDistance, environmentFog.endDistance,
            environmentFog.baseHeight, environmentFog.topHeight);
        ubo.environmentFogColor = glm::vec4(environmentFog.color, environmentFog.opacity);
        ubo.environmentFogHeightColor = glm::vec4(environmentFog.heightColor, environmentFog.heightOpacity);
    }
    if (playerController_.active()) {
        const glm::vec3 normalizedPlayerPosition = modelScale_ * (
            playerController_.position() - modelCenter_
        );
        ubo.playerPosition = glm::vec4(normalizedPlayerPosition, 1.0f);
        ubo.playerVelocity = glm::vec4(playerController_.velocity(), 0.0f);
    }

    const glm::mat4 clipFromWorld = ubo.projection * ubo.view * ubo.model;
    if (terrainScene_ && distanceFogSettings_.floatingMistOpacity > 0.0f) {
        fillFloatingMist(ubo, *terrainScene_, distanceFogSettings_.floatingMistOpacity, weatherTime, clipFromWorld);
    }
    updateSunShadowUniforms(ubo);
    prepareRealtimeEffects(ubo);
    return clipFromWorld;
}

} // namespace VulkCore
