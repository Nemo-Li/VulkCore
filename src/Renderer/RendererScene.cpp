#include "vulkcore/Scene/SceneSerializer.hpp"
#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <imgui.h>
#include <iostream>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>
#include "HdrComposition.hpp"
#include "SceneLoadTask.hpp"

#include <atomic>
#include <cmath>
#include <future>
#include <iterator>

#include "vulkcore/Physics/PhysicsWorld.hpp"
#include "vulkcore/Terrain/Grass.hpp"
#include "vulkcore/Terrain/Meadow.hpp"
#include "vulkcore/Terrain/RoadLayout.hpp"
#include "vulkcore/Terrain/Terrain.hpp"

#include <cerrno>
#include <cstdio>

namespace VulkCore {
using namespace renderer_detail;

namespace {

std::optional<std::uint32_t> nearestEnemy(const SceneDocument& scene, const auto& distanceTo) {
    std::optional<std::uint32_t> enemy;
    float nearest = std::numeric_limits<float>::max();
    for (const auto& [id, patrol] : scene.patrols) {
        const auto distance = distanceTo(id);
        if (distance && (*distance < nearest || (*distance == nearest && enemy && id < *enemy))) {
            nearest = *distance;
            enemy = id;
        }
    }
    return enemy;
}

} // namespace

void Renderer::discoverModelResources() {
    assetsDirectory_ = locateAssetsDirectory();
    modelResourcePaths_.clear();

    const auto addModelPath = [this](const std::filesystem::path& path) {
        if (path.empty()) {
            return;
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            return;
        }
        const auto existing = std::find_if(
            modelResourcePaths_.begin(),
            modelResourcePaths_.end(),
            [&path](const std::filesystem::path& candidate) {
                return pathsEqual(candidate, path);
            }
        );
        if (existing == modelResourcePaths_.end()) {
            modelResourcePaths_.push_back(path);
        }
    };

    std::error_code error;
    std::filesystem::recursive_directory_iterator iterator(
        assetsDirectory_,
        std::filesystem::directory_options::skip_permission_denied,
        error
    );
    const std::filesystem::recursive_directory_iterator end;
    for (; iterator != end && !error; iterator.increment(error)) {
        const std::filesystem::path path = iterator->path();
        if (iterator->is_regular_file(error) && isModelAssetPath(path)) {
            addModelPath(path);
        }
        error.clear();
    }

    // Keep imported models visible even when they live outside the project's
    // assets directory. Multiple instances can be present in one scene.
    for (const SceneModelResource& model : session_.document_.models) {
        addModelPath(model.path);
    }

    std::sort(
        modelResourcePaths_.begin(),
        modelResourcePaths_.end(),
        [](const std::filesystem::path& left, const std::filesystem::path& right) {
            return normalizedPath(left).string() < normalizedPath(right).string();
        }
    );
    selectedModelPreview_.reset();
    selectedModelPreviewError_.clear();
}

void Renderer::discoverModelTextureResources(
    const std::filesystem::path& modelPath,
    ModelResourceCacheEntry& cache
) {
    cache.texturePaths.clear();
    const std::filesystem::path textureDirectory = modelPath.parent_path() / "tex";
    std::error_code error;
    if (!std::filesystem::is_directory(textureDirectory, error)) {
        return;
    }

    std::filesystem::recursive_directory_iterator iterator(
        textureDirectory,
        std::filesystem::directory_options::skip_permission_denied,
        error
    );
    const std::filesystem::recursive_directory_iterator end;
    for (; iterator != end && !error; iterator.increment(error)) {
        if (!iterator->is_regular_file(error) || !isTextureAssetPath(iterator->path())) {
            error.clear();
            continue;
        }
        const std::filesystem::path candidate = normalizedPath(iterator->path());
        const auto existing = std::find_if(
            cache.texturePaths.begin(),
            cache.texturePaths.end(),
            [&candidate](const std::filesystem::path& current) {
                return pathsEqual(current, candidate);
            }
        );
        if (existing == cache.texturePaths.end()) {
            cache.texturePaths.push_back(candidate);
        }
        error.clear();
    }
    std::sort(
        cache.texturePaths.begin(),
        cache.texturePaths.end(),
        [](const std::filesystem::path& left, const std::filesystem::path& right) {
            return left.string() < right.string();
        }
    );
}

void Renderer::synchronizeModelResourceMaterial(
    const std::filesystem::path& path,
    std::size_t materialIndex,
    const MaterialData& material
) {
    const std::filesystem::path normalizedModelPath = normalizedPath(path);
    auto cacheIt = modelResourceCache_.find(normalizedModelPath.string());
    if (cacheIt != modelResourceCache_.end() && cacheIt->second.mesh != nullptr &&
        materialIndex < cacheIt->second.mesh->materials.size() &&
        &cacheIt->second.mesh->materials[materialIndex] != &material) {
        cacheIt->second.mesh->materials[materialIndex] = material;
    }

    for (const SceneModelResource& model : session_.document_.models) {
        if (!pathsEqual(model.path, normalizedModelPath) ||
            materialIndex >= model.materialCount) {
            continue;
        }
        const std::size_t sceneMaterialIndex =
            static_cast<std::size_t>(model.materialStart) + materialIndex;
        if (sceneMaterialIndex >= session_.document_.mesh.materials.size()) {
            continue;
        }
        if (&session_.document_.mesh.materials[sceneMaterialIndex] != &material) {
            session_.document_.mesh.materials[sceneMaterialIndex] = material;
        }
        session_.document_.mesh.materials[sceneMaterialIndex].userModified = true;
    }
}

void Renderer::refreshModelResourceCacheFromScene(const std::filesystem::path& path) {
    const std::filesystem::path normalizedModelPath = normalizedPath(path);
    auto cacheIt = modelResourceCache_.find(normalizedModelPath.string());
    if (cacheIt == modelResourceCache_.end() || cacheIt->second.mesh == nullptr) {
        return;
    }
    const auto sceneModelIt = std::find_if(
        session_.document_.models.begin(),
        session_.document_.models.end(),
        [&normalizedModelPath](const SceneModelResource& model) {
            return pathsEqual(model.path, normalizedModelPath);
        }
    );
    if (sceneModelIt == session_.document_.models.end()) {
        return;
    }
    for (std::size_t materialIndex = 0;
         materialIndex < sceneModelIt->materialCount;
         ++materialIndex) {
        const std::size_t sceneMaterialIndex =
            static_cast<std::size_t>(sceneModelIt->materialStart) + materialIndex;
        if (sceneMaterialIndex >= session_.document_.mesh.materials.size() ||
            materialIndex >= cacheIt->second.mesh->materials.size()) {
            break;
        }
        cacheIt->second.mesh->materials[materialIndex] =
            session_.document_.mesh.materials[sceneMaterialIndex];
    }
}

void Renderer::selectModelResource(const std::filesystem::path& path) {
    if (path.empty()) {
        return;
    }

    const std::filesystem::path normalizedModelPath = normalizedPath(path);
    selectedResourceType_ = ResourceSelectionType::Model;
    selectedResourceMaterialIndex_ = -1;
    editor_.clearSelection();
    selectedModelResourcePath_ = normalizedModelPath;

    modelImportPathBuffer_.fill('\0');
    const std::string selectedPathString = normalizedModelPath.string();
    const std::size_t selectedPathCopyCount = std::min(
        selectedPathString.size(),
        modelImportPathBuffer_.size() - 1
    );
    std::copy_n(
        selectedPathString.data(),
        selectedPathCopyCount,
        modelImportPathBuffer_.data()
    );

    selectedModelPreview_.reset();
    selectedModelPreviewError_.clear();

    ModelResourceCacheEntry& cache = modelResourceCache_[normalizedModelPath.string()];
    if (cache.mesh == nullptr && cache.error.empty()) {
        try {
            auto preview = std::make_shared<MeshData>(loadModelMesh(normalizedModelPath));
            if (preview->vertices.empty() || preview->indices.empty()) {
                throw std::runtime_error("the model contains no renderable triangles");
            }
            cache.mesh = std::move(preview);
            discoverModelTextureResources(normalizedModelPath, cache);
        } catch (const std::exception& error) {
            cache.error = error.what();
        }
    }

    refreshModelResourceCacheFromScene(normalizedModelPath);
    selectedModelPreview_ = cache.mesh;
    selectedModelPreviewError_ = cache.error;
    updateBoundingBoxVertices();
}

void Renderer::initializeEmptyScene() {
    sword_ = {};
    session_.document_.replaceMesh();
    forestPatch_.reset();
    forestSpecies_.clear();
    forestModels_.clear();
    forestInstances_.clear();
    session_.placementBatches_.clear();
    placementModels_.clear();
    placementInstances_.clear();
    mushroomInstances_.clear();
    mushroomModelResourcePath_.clear();
    mushroomModelIndex_ = std::numeric_limits<std::size_t>::max();
    if (physicsWorld_) {
        physicsWorld_->clear();
    }
    session_.simulation_ = {};
    session_.simulation_.patrolRandom.seed(std::random_device{}());
    destroyMiniMap();
    terrainScene_.reset();
    gpu_.usesRoadMesh = false;
    grassCoverage_ = {};
    meadowDetails_ = {};
    meadowDetailModel_.reset();
    ++meadowDetailRevision_;
    terrainMeadowShading_ = false;
    terrainCrowns_.clear();
    ++grassRevision_;
    for (auto& frame : gpu_.uploads.grassFrameBuffers_) {
        frame.totalInstances = 0;
        frame.pendingUploadBytes = 0;
        frame.lodSpans = {};
        frame.lodSpansContiguous = false;
        frame.lastFrameComputeActive = false;
        frame.lastFrameActiveLods = {};
        frame.lastFrameIndirectDrawCalls = 0;
    }
    gpu_.uploads.terrainGrass_ = {};
    gpu_.uploads.terrainAlbedoLayers_.reset();
    gpu_.uploads.terrainMaterialMaps_.reset();
    gpu_.uploads.terrainWaterPalette_.reset();
    gpu_.uploads.terrainWaterWaves_.reset();
    gpu_.uploads.terrainMacroAlbedo_.reset();
    gpu_.uploads.terrainRockCoverage_.reset();
    gpu_.uploads.terrainRoadMaterialLayers_ = glm::ivec3(-1);
    gpu_.uploads.terrainMeadowRockLayers_ = glm::ivec3(-1);
    terrainResourcePath_.clear();
    roadLayoutPath_.clear();
    inlineRoadPathCount_ = 0;
    waterResourcePath_.clear();
    playerController_.clear();
#ifndef VULKCORE_OHOS
    playerAudio_.reset();
    sceneMusic_.reset();
    basicAttackPressed_ = false;
#endif
    playerClickToMove_ = false;
#ifdef VULKCORE_DESKTOP_EDITOR
    playerAimClip_.reset();
#endif
    playerMoveMarker_.reset();
    playerSpawnPosition_.reset();
    playerModelResourcePath_.clear();
    playerModelAutoScale_ = 1.0f;
    playerModelGroundOffset_ = 0.0f;
    clearPlayerAfterimages();
    playerSkillEffects_.fill(std::nullopt);
    MaterialData defaultMaterial;
    defaultMaterial.name = "DefaultMaterial";
    session_.document_.mesh.materials.push_back(std::move(defaultMaterial));
    modelCenter_ = glm::vec3(0.0f);
    modelScale_ = 1.0f;
    cameraTarget_ = glm::vec3(0.0f);
    cameraBasisInitialized_ = false;
    postProcessSplitView_ = false;
    sunNodeId_ = 0;
    sunMaterialIndex_ = 0;
    sunPartIndex_ = 0;
    sunVertexStart_ = 0;
    sunIndexStart_ = 0;
    sunPresent_ = false;
    tornadoPreviewTransform_ = glm::mat4(1.0f);
}

void Renderer::appendTerrainToScene(const TerrainMeshData& terrainMesh) {
    if (terrainMesh.indices.empty()) {
        // Reserve the terrain slot so later saved material indices remain stable.
        MaterialData terrainMaterial;
        terrainMaterial.name = "Terrain (.mate)";
        session_.document_.mesh.materials.push_back(std::move(terrainMaterial));
        return;
    }
    if (terrainMesh.vertices.empty() || terrainMesh.chunks.empty()) {
        throw std::runtime_error("terrain contains indices without heightmap geometry");
    }
    if (session_.document_.mesh.vertices.size() > std::numeric_limits<std::uint32_t>::max() -
            terrainMesh.vertices.size() ||
        session_.document_.mesh.indices.size() > std::numeric_limits<std::uint32_t>::max() -
            terrainMesh.indices.size()) {
        throw std::runtime_error("BOTW terrain exceeds the renderer's 32-bit mesh limits");
    }
    MaterialData terrainMaterial;
    terrainMaterial.name = "Terrain (.mate)";
    terrainMaterial.baseColor = glm::vec4(1.0f);
    terrainMaterial.roughness = 0.95f;
    terrainMaterial.shaderConfiguration.shader(ShaderStage::Vertex) =
        "shader_terrain.vert";
    terrainMaterial.shaderConfiguration.shader(ShaderStage::Fragment) =
        "shader_terrain.frag";
    const std::uint32_t terrainMaterialIndex = static_cast<std::uint32_t>(
        session_.document_.mesh.materials.size()
    );
    session_.document_.mesh.materials.push_back(std::move(terrainMaterial));

    const std::uint32_t vertexOffset = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const std::uint32_t indexOffset = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    session_.document_.mesh.vertices.insert(
        session_.document_.mesh.vertices.end(),
        terrainMesh.vertices.begin(),
        terrainMesh.vertices.end()
    );
    session_.document_.mesh.bindPoseVertices.insert(
        session_.document_.mesh.bindPoseVertices.end(),
        terrainMesh.vertices.begin(),
        terrainMesh.vertices.end()
    );
    session_.document_.mesh.skinSourceVertices.insert(
        session_.document_.mesh.skinSourceVertices.end(),
        terrainMesh.vertices.begin(),
        terrainMesh.vertices.end()
    );
    for (const std::uint32_t index : terrainMesh.indices) {
        session_.document_.mesh.indices.push_back(index + vertexOffset);
    }

    ModelNode terrainNode;
    terrainNode.name = "BOTW Terrain";
    terrainNode.nodeId = kTerrainSceneNodeId;
    terrainNode.meshCount = 0;
    terrainNode.globalTransform = glm::mat4(1.0f);
    terrainNode.hasBounds = false;

    for (std::size_t chunkIndex = 0; chunkIndex < terrainMesh.chunks.size(); ++chunkIndex) {
        const TerrainChunkMesh& chunkMesh = terrainMesh.chunks[chunkIndex];
        if (chunkMesh.indexCount == 0) continue;
        if (chunkIndex > std::numeric_limits<std::uint32_t>::max() - kTerrainChunkNodeBase) {
            throw std::runtime_error("BOTW terrain chunk node IDs overflow 32-bit storage");
        }
        const std::uint32_t chunkNodeId = kTerrainChunkNodeBase +
            static_cast<std::uint32_t>(chunkIndex);
        const std::uint32_t partIndex = static_cast<std::uint32_t>(session_.document_.mesh.parts.size());
        session_.document_.mesh.parts.push_back({
            indexOffset + static_cast<std::uint32_t>(chunkMesh.indexOffset),
            static_cast<std::uint32_t>(chunkMesh.indexCount),
            terrainMaterialIndex,
            chunkNodeId,
            TerrainChunkBounds{chunkMesh.boundsMinimum, chunkMesh.boundsMaximum}
        });
        // Keep triangle order (including shared edges). Blocks of 8192
        // triangles align with a 64x64 patch on the standard terrain grid.
        constexpr std::uint32_t block = 8192 * 3;
        auto& part = session_.document_.mesh.parts.back();
        if (part.indexCount > block) {
            for (std::uint32_t start = 0; start < part.indexCount; ) {
                const auto count = std::min(block, part.indexCount - start);
                const auto indices = std::span(terrainMesh.indices).subspan(chunkMesh.indexOffset + start, count);
                const auto p = terrainMesh.vertices[indices.front()].position;
                TerrainChunkBounds box{p, p};
                for (auto index : indices) {
                    const auto& position = terrainMesh.vertices[index].position;
                    box.minimum = glm::min(box.minimum, position);
                    box.maximum = glm::max(box.maximum, position);
                }
                part.terrainSections.push_back({{part.firstIndex + start, count}, box});
                start += count;
            }
        }
        ++terrainNode.meshCount;

        ModelNode chunkNode;
        chunkNode.name = "Chunk LOD" + std::to_string(chunkMesh.lod) + " (" +
            std::to_string(chunkMesh.coordinate.x) + ", " +
            std::to_string(chunkMesh.coordinate.y) + ")";
        chunkNode.nodeId = chunkNodeId;
        chunkNode.meshCount = chunkMesh.tileCount;
        chunkNode.globalTransform = glm::mat4(1.0f);
        chunkNode.meshPartIndices.push_back(partIndex);
        chunkNode.hasBounds = true;
        chunkNode.boundsMinimum = chunkMesh.boundsMinimum;
        chunkNode.boundsMaximum = chunkMesh.boundsMaximum;
        terrainNode.children.push_back(std::move(chunkNode));

        if (!terrainNode.hasBounds) {
            terrainNode.boundsMinimum = chunkMesh.boundsMinimum;
            terrainNode.boundsMaximum = chunkMesh.boundsMaximum;
            terrainNode.hasBounds = true;
        } else {
            terrainNode.boundsMinimum = glm::min(
                terrainNode.boundsMinimum,
                chunkMesh.boundsMinimum
            );
            terrainNode.boundsMaximum = glm::max(
                terrainNode.boundsMaximum,
                chunkMesh.boundsMaximum
            );
        }
    }

    if (terrainNode.children.empty()) {
        throw std::runtime_error("BOTW terrain chunks contain no triangles");
    }
    session_.document_.mesh.additionalNodes.push_back(std::move(terrainNode));
}

void Renderer::appendRoadToScene(const TerrainMeshData& roadMesh) {
    if (roadMesh.indices.empty()) return;

    const auto vertexOffset = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const auto indexOffset = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    const auto materialIndex = static_cast<std::uint32_t>(session_.document_.mesh.materials.size());
    const auto partIndex = static_cast<std::uint32_t>(session_.document_.mesh.parts.size());
    session_.document_.mesh.vertices.insert(session_.document_.mesh.vertices.end(), roadMesh.vertices.begin(), roadMesh.vertices.end());
    session_.document_.mesh.bindPoseVertices.insert(session_.document_.mesh.bindPoseVertices.end(), roadMesh.vertices.begin(), roadMesh.vertices.end());
    session_.document_.mesh.skinSourceVertices.insert(session_.document_.mesh.skinSourceVertices.end(), roadMesh.vertices.begin(), roadMesh.vertices.end());
    for (const auto index : roadMesh.indices) session_.document_.mesh.indices.push_back(vertexOffset + index);

    MaterialData material;
    material.name = "Terrain Road";
    material.roughness = 1.0f;
    session_.document_.mesh.materials.push_back(std::move(material));
    session_.document_.mesh.parts.push_back({indexOffset, static_cast<std::uint32_t>(roadMesh.indices.size()),
        materialIndex, kTerrainRoadSceneNodeId});

    ModelNode node;
    node.name = "Terrain Road";
    node.nodeId = kTerrainRoadSceneNodeId;
    node.meshCount = 1;
    node.meshPartIndices.push_back(partIndex);
    node.hasBounds = true;
    node.boundsMinimum = node.boundsMaximum = roadMesh.vertices.front().position;
    for (const auto& vertex : roadMesh.vertices) {
        node.boundsMinimum = glm::min(node.boundsMinimum, vertex.position);
        node.boundsMaximum = glm::max(node.boundsMaximum, vertex.position);
    }
    session_.document_.mesh.additionalNodes.push_back(std::move(node));
}

void Renderer::appendWaterToScene(const TerrainMeshData& waterMesh) {
    if (waterMesh.vertices.empty() || waterMesh.indices.empty() ||
        waterMesh.chunks.empty()) {
        return;
    }
    if (session_.document_.mesh.vertices.size() > std::numeric_limits<std::uint32_t>::max() -
            waterMesh.vertices.size() ||
        session_.document_.mesh.indices.size() > std::numeric_limits<std::uint32_t>::max() -
            waterMesh.indices.size()) {
        throw std::runtime_error("BOTW water exceeds the renderer's 32-bit mesh limits");
    }

    MaterialData waterMaterial;
    waterMaterial.name = "BOTW Water (terrain_water)";
    waterMaterial.baseColor = glm::vec4(0.84f, 0.96f, 1.0f, 1.0f);
    waterMaterial.metallic = 0.05f;
    waterMaterial.roughness = 0.18f;
    waterMaterial.opacity = 1.0f;
    waterMaterial.blendMode = MaterialData::BlendMode::AlphaBlend;
    waterMaterial.depthWrite = false;
    waterMaterial.doubleSided = true;
    waterMaterial.shaderConfiguration.shader(ShaderStage::Vertex) =
        "shader_water.vert";
    waterMaterial.shaderConfiguration.shader(ShaderStage::Fragment) =
        "shader_water.frag";
    waterMaterial.waterShaderSettings.flowDirection = glm::vec2(0.0f, 1.0f);
    waterMaterial.waterShaderSettings.flowSpeed = 0.18f;
    waterMaterial.waterShaderSettings.flowStrength = 0.85f;
    waterMaterial.waterShaderSettings.flowTurbulence = 0.3f;
    waterMaterial.waterShaderSettings.waveScale = 1.0f;
    waterMaterial.waterShaderSettings.waveHeight = 0.035f;
    const std::uint32_t waterMaterialIndex = static_cast<std::uint32_t>(
        session_.document_.mesh.materials.size()
    );
    session_.document_.mesh.materials.push_back(std::move(waterMaterial));
    // Retain the slot so saved material overrides keep their indices.
    if (!kWaterRenderingEnabled) return;

    const std::uint32_t vertexOffset = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const std::uint32_t indexOffset = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    session_.document_.mesh.vertices.insert(
        session_.document_.mesh.vertices.end(),
        waterMesh.vertices.begin(),
        waterMesh.vertices.end()
    );
    session_.document_.mesh.bindPoseVertices.insert(
        session_.document_.mesh.bindPoseVertices.end(),
        waterMesh.vertices.begin(),
        waterMesh.vertices.end()
    );
    session_.document_.mesh.skinSourceVertices.insert(
        session_.document_.mesh.skinSourceVertices.end(),
        waterMesh.vertices.begin(),
        waterMesh.vertices.end()
    );
    for (const std::uint32_t index : waterMesh.indices) {
        session_.document_.mesh.indices.push_back(index + vertexOffset);
    }

    ModelNode waterNode;
    waterNode.name = "BOTW Water";
    waterNode.nodeId = kWaterSceneNodeId;
    waterNode.globalTransform = glm::mat4(1.0f);
    waterNode.hasBounds = false;
    for (std::size_t chunkIndex = 0; chunkIndex < waterMesh.chunks.size(); ++chunkIndex) {
        const TerrainChunkMesh& chunkMesh = waterMesh.chunks[chunkIndex];
        if (chunkMesh.indexCount == 0) {
            continue;
        }
        if (chunkIndex > std::numeric_limits<std::uint32_t>::max() -
                kWaterChunkNodeBase) {
            throw std::runtime_error("BOTW water tile node IDs overflow 32-bit storage");
        }
        const std::uint32_t chunkNodeId = kWaterChunkNodeBase +
            static_cast<std::uint32_t>(chunkIndex);
        const std::uint32_t partIndex = static_cast<std::uint32_t>(session_.document_.mesh.parts.size());
        session_.document_.mesh.parts.push_back({
            indexOffset + static_cast<std::uint32_t>(chunkMesh.indexOffset),
            static_cast<std::uint32_t>(chunkMesh.indexCount),
            waterMaterialIndex,
            chunkNodeId,
            TerrainChunkBounds{chunkMesh.boundsMinimum, chunkMesh.boundsMaximum}
        });

        ModelNode chunkNode;
        chunkNode.name = "Water tile (" +
            std::to_string(chunkMesh.coordinate.x) + ", " +
            std::to_string(chunkMesh.coordinate.y) + ")";
        chunkNode.nodeId = chunkNodeId;
        chunkNode.meshCount = chunkMesh.tileCount;
        chunkNode.globalTransform = glm::mat4(1.0f);
        chunkNode.meshPartIndices.push_back(partIndex);
        chunkNode.hasBounds = true;
        chunkNode.boundsMinimum = chunkMesh.boundsMinimum;
        chunkNode.boundsMaximum = chunkMesh.boundsMaximum;
        waterNode.children.push_back(std::move(chunkNode));

        if (!waterNode.hasBounds) {
            waterNode.boundsMinimum = chunkMesh.boundsMinimum;
            waterNode.boundsMaximum = chunkMesh.boundsMaximum;
            waterNode.hasBounds = true;
        } else {
            waterNode.boundsMinimum = glm::min(
                waterNode.boundsMinimum,
                chunkMesh.boundsMinimum
            );
            waterNode.boundsMaximum = glm::max(
                waterNode.boundsMaximum,
                chunkMesh.boundsMaximum
            );
        }
    }

    if (!waterNode.children.empty()) {
        session_.document_.mesh.additionalNodes.push_back(std::move(waterNode));
    }
}

void Renderer::appendPlayerToScene() {
    if (!terrainScene_ || findSceneNodeById(session_.document_.mesh, kPlayerSceneNodeId) != nullptr) {
        return;
    }

    const CapsuleMeshData capsule = createCapsuleMesh(
        PlayerSettings::kBotwLinkHeight,
        PlayerSettings::kBotwLinkRadius
    );
    if (capsule.vertices.empty() || capsule.indices.empty()) {
        throw std::runtime_error("player capsule mesh contains no renderable triangles");
    }
    if (session_.document_.mesh.vertices.size() > std::numeric_limits<std::uint32_t>::max() -
            capsule.vertices.size() ||
        session_.document_.mesh.indices.size() > std::numeric_limits<std::uint32_t>::max() -
            capsule.indices.size()) {
        throw std::runtime_error("player capsule exceeds the renderer's 32-bit mesh limits");
    }

    MaterialData playerMaterial;
    playerMaterial.name = "BOTW Link Capsule";
    playerMaterial.baseColor = glm::vec4(0.18f, 0.38f, 0.82f, 1.0f);
    playerMaterial.roughness = 0.7f;
    playerMaterial.doubleSided = true;
    const std::uint32_t materialIndex = static_cast<std::uint32_t>(
        session_.document_.mesh.materials.size()
    );
    session_.document_.mesh.materials.push_back(std::move(playerMaterial));

    const std::uint32_t vertexOffset = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const std::uint32_t indexOffset = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    for (const Vertex& vertex : capsule.vertices) {
        session_.document_.mesh.vertices.push_back(vertex);
        session_.document_.mesh.bindPoseVertices.push_back(vertex);
        session_.document_.mesh.skinSourceVertices.push_back(vertex);
    }
    for (const std::uint32_t index : capsule.indices) {
        session_.document_.mesh.indices.push_back(index + vertexOffset);
    }

    ModelNode playerNode;
    playerNode.name = "Player (Link Capsule)";
    playerNode.nodeId = kPlayerSceneNodeId;
    playerNode.objectType = SceneObjectType::Player;
    playerNode.meshCount = 1;
    playerNode.globalTransform = glm::mat4(1.0f);
    playerNode.meshPartIndices.push_back(static_cast<std::uint32_t>(session_.document_.mesh.parts.size()));
    playerNode.hasBounds = true;
    playerNode.boundsMinimum = glm::vec3(
        -PlayerSettings::kBotwLinkRadius,
        0.0f,
        -PlayerSettings::kBotwLinkRadius
    );
    playerNode.boundsMaximum = glm::vec3(
        PlayerSettings::kBotwLinkRadius,
        PlayerSettings::kBotwLinkHeight,
        PlayerSettings::kBotwLinkRadius
    );
    session_.document_.mesh.parts.push_back({
        indexOffset,
        static_cast<std::uint32_t>(capsule.indices.size()),
        materialIndex,
        kPlayerSceneNodeId
    });
    session_.document_.mesh.additionalNodes.push_back(std::move(playerNode));
}

void Renderer::appendGrassToScene(const TerrainScene& terrain, bool terrainDetails) {
    const auto makeMaterial = [&](const char* name, const char* texture) {
        MaterialData material;
        material.name = name;
        material.roughness = 0.92f;
        material.doubleSided = true;
        if (texture) material.texturePath = (assetsDirectory_.empty() ? locateAssetsDirectory() : assetsDirectory_) /
            "textures" / texture;
        material.shaderConfiguration.shader(ShaderStage::Vertex) =
            terrain.isMeadow() ? "shader_grass_meadow.vert" : kGrassVertexShader;
        material.shaderConfiguration.shader(ShaderStage::Fragment) =
            terrain.isMeadow() ? "shader_grass_meadow.frag" : "shader_grass.frag";

        const auto index = static_cast<std::uint32_t>(session_.document_.mesh.materials.size());
        session_.document_.mesh.materials.push_back(std::move(material));
        return index;
    };
    // Painted blades use their own samplers. Share the existing material slot
    // with the hillside atlas so saved material indices remain stable.
    const auto grassMaterial = makeMaterial("World Grass",
        terrainMeadowShading_ && kGrassCrossCardsEnabled ? "meadow_trees.png" : nullptr);
    const auto flowerMaterial = terrain.isMeadow() ? grassMaterial : terrainDetails
        ? makeMaterial("Terrain Flowers and Ground Details", nullptr)
        : makeMaterial("Meadow Wildflowers", "botw_wildflowers.png");
    ModelNode grassNode;
    grassNode.name = "World Grass";
    grassNode.nodeId = kGrassSceneNodeId;
    grassNode.globalTransform = glm::mat4(1.0f);
    grassNode.hasBounds = true;
    grassNode.boundsMinimum = terrain.boundsMinimum();
    grassNode.boundsMaximum = terrain.boundsMaximum();

    constexpr std::array<const char*, kGrassLods.size()> lodNames{
        "LOD0 Near Curved Blades", "LOD1 Grass Billboards", "Wildflower Cross Cards",
        "Small Yellow Flowers", "Terrain Flowers and Ground Details", "Distant Hillside Woods"
    };
    for (std::size_t layer = 0; layer < lodNames.size(); ++layer) {
        const auto lod = kGrassLods[layer];
        if constexpr (!kGrassCrossCardsEnabled) {
            if (lod == GrassLod::CrossCard && !terrain.isMeadow()) continue;
        }
        const bool woods = lod == GrassLod::DistantWoods;
        if (woods) {
            if (!terrainMeadowShading_ || !kGrassCrossCardsEnabled) continue;
        } else if (!isGrassVegetation(lod) && (terrain.isMeadow() || (lod == GrassLod::TerrainDetail) != terrainDetails)) {
            continue;
        }
        ModelNode node;
        node.name = (terrain.isMeadow() || terrainMeadowShading_) && lod == GrassLod::CrossCard
            ? "LOD1 Far Blades" : lodNames[layer];
        node.nodeId = kGrassLodNodeBase + static_cast<std::uint32_t>(lod);
        node.globalTransform = glm::mat4(1.0f);
        node.meshCount = 1;
        node.meshPartIndices.push_back(static_cast<std::uint32_t>(session_.document_.mesh.parts.size()));
        // Both decoration modes occupy the same material slot for saved scenes.
        const auto material = (isGrassVegetation(lod) || woods) ? grassMaterial : flowerMaterial;
        // Each layer has a regular scene part for material/visibility controls.
        // Its instance ranges live outside the shared scene mesh.
        session_.document_.mesh.parts.push_back({0, 0, material, node.nodeId});
        grassNode.children.push_back(std::move(node));
        ++grassNode.meshCount;
    }
    session_.document_.mesh.additionalNodes.push_back(std::move(grassNode));
}

#ifdef VULKCORE_DESKTOP_EDITOR
static std::optional<PhysicsWorld::AimRay> screenAimRay(const glm::mat4& clipFromScene, glm::vec2 mouse) {
    const auto* viewport = ImGui::GetMainViewport();
    const glm::dvec2 size(viewport->Size.x, viewport->Size.y);
    if (size.x <= 0.0 || size.y <= 0.0) return std::nullopt;
    const glm::dvec2 uv = glm::dvec2(mouse.x - viewport->Pos.x, mouse.y - viewport->Pos.y) / size;
    if (uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0) return std::nullopt;
    const glm::dvec2 ndc = uv * 2.0 - 1.0;
    const glm::dmat4 sceneFromClip = glm::inverse(glm::dmat4(clipFromScene));
    const glm::dvec4 near = sceneFromClip * glm::dvec4(ndc, 0.0, 1.0);
    const glm::dvec4 ahead = sceneFromClip * glm::dvec4(ndc, 0.99, 1.0);
    const glm::dvec3 origin = glm::dvec3(near) / near.w;
    const glm::vec3 direction(glm::normalize(glm::dvec3(ahead) / ahead.w - origin));
    return PhysicsWorld::AimRay{glm::vec3(origin), direction};
}
#endif

void Renderer::updatePlayerController(float deltaSeconds, bool viewportHovered, bool castQ) {
    if (!terrainScene_ || !playerController_.active()) {
        if (terrainScene_ && !session_.simulation_.gravity.empty()) physicsWorld_->simulate(deltaSeconds);
        return;
    }
    if (meadowDetailModel_) {
        const auto p = playerController_.position();
        if (meadowDetails_.updateColliders(*terrainScene_, {p.x, p.z})) {
            physicsWorld_->updateTerrainProps(session_.document_.mesh,
                forestModels_[*meadowDetailModel_].parts, meadowDetails_.colliders());
        }
    }
    postProcessSplitView_ = false;
    const ImGuiIO& io = ImGui::GetIO();
#ifdef VULKCORE_OHOS
    // Touch look is routed to the player separately from ImGui's pointer.
    viewportHovered = true;
#endif
    const bool keyboardCaptured = editor_.sceneEditMode_ || effectCamera_ || io.WantTextInput;
    auto gamepad = readGamepad(window_);
    if (castQ) gamepad.buttons[static_cast<unsigned>(Key::SkillQ)] = true;
#ifdef VULKCORE_DESKTOP_EDITOR
    // Pick against the displayed camera before simulating this frame, like E.
    if (playerAimClip_ && !keyboardCaptured && !terrainEditorActive())
        updatePlayerMoveClick(*playerAimClip_, viewportHovered);
#endif
    if (editor_.sceneEditMode_ || effectCamera_ || (!keyboardCaptured && gamepad.moving())) {
        playerController_.cancelMove();
        playerMoveMarker_.reset();
    }
    // A mouse drag can make an ImGui item active without requiring text input.
    std::array<bool, kPlayerSkillCount> skillEnabled{};
    for (std::size_t index = 0; index < skillEnabled.size(); ++index) {
        // Click-to-move scenes can play skill animations without a bound visual effect.
        skillEnabled[index] = playerSkillEffects_[index].has_value() ||
            (playerClickToMove_ && session_.simulation_.playerClips.skills[index].has_value());
    }
    std::optional<std::uint32_t> dashTarget;
    if (playerClickToMove_ && !session_.document_.characterCapsules.empty()) {
        const bool automatic = gamepad.pressed(Key::SkillE);
        std::optional<PhysicsWorld::AimRay> aim;
#ifdef VULKCORE_DESKTOP_EDITOR
        if (!automatic && canIssuePlayerMove() && viewportHovered && playerAimClip_ &&
            !ImGui::IsAnyItemActive() && !ImGui::GetDragDropPayload()) {
            aim = screenAimRay(*playerAimClip_, {io.MousePos.x, io.MousePos.y});
        }
#endif
        if (!keyboardCaptured && !terrainEditorActive() && !playerController_.debugModeEnabled() &&
            (automatic || aim)) {
            dashTarget = nearestEnemy(session_.document_, [&](std::uint32_t id) {
                return physicsWorld_->dashTargetDistance(id, aim);
            });
        }
        skillEnabled[static_cast<std::size_t>(PlayerSkill::E)] = dashTarget.has_value();
#ifdef VULKCORE_DESKTOP_EDITOR
        if (dashTarget && aim) {
            auto* draw = ImGui::GetForegroundDrawList();
            const ImVec2 at(io.MousePos.x + 19, io.MousePos.y - 14);
            draw->AddCircleFilled(at, 11.0f, IM_COL32(12, 31, 36, 225));
            draw->AddCircle(at, 11.0f, IM_COL32(97, 241, 223, 255), 24, 1.5f);
            const auto size = ImGui::CalcTextSize("E");
            draw->AddText({at.x - size.x * 0.5f, at.y - size.y * 0.5f}, IM_COL32_WHITE, "E");
        }
#endif
    }
    playerController_.update(
        window_,
        deltaSeconds,
        *physicsWorld_,
        keyboardCaptured,
        !viewportHovered || effectCamera_ || terrainEditorActive(),
        gamepad,
        skillEnabled,
        dashTarget,
        session_.simulation_.movementFactor()
    );
    if (playerController_.dashStarted()) playerMoveMarker_.reset();
#ifdef VULKCORE_DESKTOP_EDITOR
    {
        // A click swings the sword. Dragging the same button still orbits the camera.
        const bool available = canIssuePlayerMove() && viewportHovered && !terrainEditorActive() &&
            !keyboardCaptured && !ImGui::IsAnyItemActive() && !ImGui::GetDragDropPayload() &&
            !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        if (!available || ImGui::IsMouseDragging(ImGuiMouseButton_Left)) basicAttackPressed_ = false;
        if (available && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) basicAttackPressed_ = true;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            const bool basicStarted = basicAttackPressed_ &&
                io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < io.MouseDragThreshold * io.MouseDragThreshold &&
                playerController_.beginBasicAttack();
            basicAttackPressed_ = false;
            if (basicStarted) playerMoveMarker_.reset();
        }
    }
#endif
#ifndef VULKCORE_OHOS
    if (playerAudio_) {
        const auto& idle = session_.simulation_.playerClips.idle;
        const bool resting = !editor_.sceneEditMode_ && !effectCamera_ && !playerController_.moving() &&
            !playerController_.attacking() && !playerController_.dashing() && playerController_.grounded() && idle.current;
        playerAudio_->update({playerController_.basicAttackStarted(), playerController_.triggeredSkill(),
            playerController_.dashAnimationTimeSeconds(), playerController_.airStrikePhase(),
            resting, idle.elapsed, resting ? idle.current->gesture : PlayerGesture::None});
    }
#endif
    updatePlayerSkillEffects();
    if (!terrainEditorActive()) updatePlayerCamera();
}

bool Renderer::canIssuePlayerMove() const {
    return playerController_.active() && playerController_.clickToMoveEnabled() && terrainScene_ &&
        !editor_.sceneEditMode_ && !effectCamera_ && fixedFrameOutput_.empty() &&
        session_.pending() == SceneChange::None;
}

void Renderer::issuePlayerMove(const glm::vec3& destination) {
    playerController_.setMoveDestination({destination.x, destination.z});
    playerMoveMarker_ = PlayerMoveMarker{destination};
}

#ifdef VULKCORE_DESKTOP_EDITOR
void Renderer::updatePlayerMoveClick(const glm::mat4& clipFromScene, bool viewportHovered) {
    if (!canIssuePlayerMove() || !viewportHovered || !ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
        ImGui::IsAnyItemActive() || ImGui::GetDragDropPayload() ||
        ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        return;
    }
    const auto& mouse = ImGui::GetIO().MousePos;
    const auto& area = editor_.sceneEditorViewport_;
    if (toolUiVisible() && (mouse.x < area.x || mouse.x >= area.z || mouse.y < area.y || mouse.y >= area.w)) {
        return;
    }

    if (const auto ray = screenAimRay(clipFromScene, {mouse.x, mouse.y})) {
        const auto enemy = nearestEnemy(session_.document_, [&](std::uint32_t id) {
            return physicsWorld_->characterHitDistance(id, *ray);
        });
        if (enemy && playerController_.setAttackTarget(*enemy)) {
            playerMoveMarker_ = PlayerMoveMarker{physicsWorld_->characterTarget(*enemy)->foot};
            return;
        }
    }
    if (const auto hit = terrainHitAtMouse(clipFromScene)) issuePlayerMove(*hit);
}

std::optional<glm::vec3> Renderer::terrainHitAtMouse(const glm::mat4& clipFromScene) const {
    // The scene renders across the framebuffer. The editor viewport gates input,
    // but does not change the coordinate space used by the projection.
    const auto& mouse = ImGui::GetIO().MousePos;
    return terrainHitAtScreen(clipFromScene, {mouse.x, mouse.y});
}

std::optional<glm::vec3> Renderer::terrainHitAtScreen(const glm::mat4& clipFromScene, glm::vec2 mouse) const {
    const auto ray = screenAimRay(clipFromScene, mouse);
    if (!ray) return std::nullopt;
    const float terrainSpan = terrainScene_ ? glm::length(terrainScene_->boundsMaximum() - terrainScene_->boundsMinimum()) : 0.0f;
    return physicsWorld_->raycastTerrain(ray->origin, ray->direction, std::max(100.0f / modelScale_, 2.0f * terrainSpan));
}
#endif

void Renderer::updatePlayerCamera() {
    if (effectCamera_) return;
    if (!terrainScene_ || !playerController_.active()) {
        cameraTarget_ = glm::vec3(0.0f);
        return;
    }
    const float safeScale = std::max(modelScale_, std::numeric_limits<float>::epsilon());
    const PlayerCameraView view = playerController_.cameraView(*physicsWorld_);
    cameraTarget_ = safeScale * (view.target - modelCenter_);
    cameraPosition_ = safeScale * (view.position - modelCenter_);
    cameraBasisInitialized_ = false;
}

const SceneModelResource* Renderer::sceneModelResourceForNode(
    const ModelNode& node
) const {
    for (const SceneModelResource& model : session_.document_.models) {
        if (node.nodeId >= model.rootNodeId &&
            node.nodeId - model.rootNodeId < kSceneModelNodeStride) {
            return &model;
        }
    }
    return nullptr;
}

void Renderer::clearSceneData(bool rebuildResources) {
    gpu_.frames.context_->waitIdle();
    editor_.clearSelection();
    editor_.pendingSceneNodeRemoval_.reset();
    session_.document_.path.clear();
    session_.roadPaint_.clear();
    ochreDirtRatio_ = kDefaultOchreDirtRatio;
    roadIndexRevision_ = 0;
    for (auto& frame : gpu_.uploads.roadFrameBuffers_) frame.revision = 0;
#ifdef VULKCORE_DESKTOP_EDITOR
    editor_.resourceBrowser_.pendingModelImport.clear();
    editor_.editorShader_ = {};
    editor_.editorShaderRequested_ = false;
    editor_.editorShaderApplyRequested_ = false;
    editor_.editorFilePicker_ = {};
    editor_.terrainEditorCamera_.reset();
    editor_.sceneEditTool_ = DesktopEditor::SceneEditTool::LocatePlayer;
    editor_.selectedPlacement_.reset();
    editor_.placementClick_ = DesktopEditor::PlacementClick::Select;
    editor_.placementImports_.clear();
    editor_.placementStatus_.clear();
    editor_.terrainEditorTopDown_ = false;
    editor_.roadBrushDragging_ = false;
    editor_.roadStrokeHasPoint_ = false;
#endif
    skyboxEnabled_ = false;
    skyboxTexturePath_.clear();
    grassHeightScale_ = 1.0f;
    terrainDetailsEnabled_ = false;
    grassGrowth_ = {};
    cameraPosition_ = {0.0f, 0.0f, 4.0f};
    ambientLightColor_ = {0.18f, 0.21f, 0.24f};
    ambientLightIntensity_ = 1.0f;
    sunLightDirection_ = {0.45f, 0.55f, 0.75f};
    sunLightColor_ = {0.82f, 0.86f, 0.9f};
    sunLightIntensity_ = 1.0f;
    postProcessEffect_ = 0;
    postProcessStrength_ = 1.0f;
    postProcessParameter_ = 0.5f;
    postProcessSplitPosition_ = 0.5f;
    session_.document_.removed.clear();
    session_.simulation_.transforms.clear();
    session_.simulation_.visibility.clear();
    particleSystems_.clear();
    realtimeEffects_.clear();
    particleDrawRanges_.clear();
    particleVertices_.clear();
    hdrSettings_ = {};
    distanceFogSettings_ = {};
    authoredView_ = {};
    effectCamera_.reset();
    previousSceneCamera_.reset();
    cameraOrbitDragging_ = false;
    transitionSettings_ = {};
    transitionPlayer_ = {};
    configureHdrComposition();
    gpu_.uploads.particleTextures_.clear();
    session_.document_.models.clear();
    nextSceneModelInstanceIndex_ = 0;
    initializeEmptyScene();
    selectedModelResourcePath_.clear();
    selectedModelPreview_.reset();
    selectedModelPreviewError_.clear();
    selectedResourceType_ = ResourceSelectionType::Model;
    selectedResourceMaterialIndex_ = -1;
    modelImportPathBuffer_.fill('\0');
    boundingBoxVertices_.fill(Vertex{});

    if (rebuildResources) {
        createVertexBuffer();
        gpu_.commitMesh(session_.document_.mesh.indices);
        createParticleTextures();
        rebuildMaterialResources();
    }
}

void Renderer::recalculateSceneBounds() {
    if (authoredView_.enabled || session_.document_.mesh.vertices.empty() || session_.document_.mesh.parts.empty()) {
        modelCenter_ = glm::vec3(0.0f);
        modelScale_ = 1.0f;
        return;
    }

    glm::vec3 minimum(std::numeric_limits<float>::max());
    glm::vec3 maximum(std::numeric_limits<float>::lowest());
    bool hasVisibleVertex = false;
    for (const MeshPart& part : session_.document_.mesh.parts) {
        if (session_.document_.removed.contains(part.nodeId)) {
            continue;
        }
        const std::size_t firstIndex = part.firstIndex;
        const std::size_t endIndex = std::min<std::size_t>(
            session_.document_.mesh.indices.size(),
            firstIndex + part.indexCount
        );
        for (std::size_t index = firstIndex; index < endIndex; ++index) {
            const std::uint32_t vertexIndex = session_.document_.mesh.indices[index];
            if (vertexIndex >= session_.document_.mesh.vertices.size()) {
                continue;
            }
            minimum = glm::min(minimum, session_.document_.mesh.vertices[vertexIndex].position);
            maximum = glm::max(maximum, session_.document_.mesh.vertices[vertexIndex].position);
            hasVisibleVertex = true;
        }
    }
    if (!hasVisibleVertex) {
        modelCenter_ = glm::vec3(0.0f);
        modelScale_ = 1.0f;
        return;
    }
    const glm::vec3 extent = maximum - minimum;
    const float largestExtent = std::max(extent.x, std::max(extent.y, extent.z));
    if (largestExtent <= std::numeric_limits<float>::epsilon()) {
        throw std::runtime_error("scene has no measurable bounds");
    }
    modelCenter_ = (minimum + maximum) * 0.5f;
    modelScale_ = 1.8f / largestExtent;
}

void Renderer::appendImportedModel(
    MeshData importedMesh,
    const std::filesystem::path& path,
    std::optional<std::uint32_t> preferredRootNodeId,
    bool playerModel,
    bool updateBounds
) {
    float playerAutoScale = 1.0f;
    float playerGroundOffset = 0.0f;
    if (playerModel) {
        if (!importedMesh.hierarchy.hasBounds) {
            throw std::runtime_error("player model has no measurable bounds");
        }
        const float modelHeight = importedMesh.hierarchy.boundsMaximum.y -
            importedMesh.hierarchy.boundsMinimum.y;
        if (!std::isfinite(modelHeight) ||
            modelHeight <= std::numeric_limits<float>::epsilon()) {
            throw std::runtime_error("player model has an invalid height");
        }
        playerAutoScale = PlayerSettings::kBotwLinkHeight / modelHeight;
        playerGroundOffset = -importedMesh.hierarchy.boundsMinimum.y;
    }

    std::uint32_t modelIndex = nextSceneModelInstanceIndex_;
    std::uint32_t nodeOffset = 0;
    if (playerModel) {
        if (preferredRootNodeId.has_value()) {
            throw std::runtime_error("a player model cannot use a scene model root node ID");
        }
        const bool duplicatePlayerModel = std::any_of(
            session_.document_.models.begin(),
            session_.document_.models.end(),
            [](const SceneModelResource& model) {
                return model.playerModel;
            }
        );
        if (duplicatePlayerModel ||
            findSceneNodeById(session_.document_.mesh, kPlayerSceneNodeId) != nullptr) {
            throw std::runtime_error("scene already contains a player model");
        }
        nodeOffset = kPlayerSceneNodeId;
    } else if (preferredRootNodeId.has_value()) {
        const std::uint32_t rootNodeId = *preferredRootNodeId;
        if (rootNodeId == 0 ||
            (rootNodeId - 1u) % kSceneModelNodeStride != 0) {
            throw std::runtime_error("scene contains an invalid model root node ID");
        }
        modelIndex = (rootNodeId - 1u) / kSceneModelNodeStride;
        nodeOffset = rootNodeId;
        const bool duplicateRoot = std::any_of(
            session_.document_.models.begin(),
            session_.document_.models.end(),
            [rootNodeId](const SceneModelResource& model) {
                return model.rootNodeId == rootNodeId;
            }
        );
        if (duplicateRoot) {
            throw std::runtime_error("scene contains duplicate model root node IDs");
        }
    } else {
        if (modelIndex >= (std::numeric_limits<std::uint32_t>::max() - 1u) /
                kSceneModelNodeStride) {
            throw std::runtime_error("scene contains too many model instances");
        }
        nodeOffset = 1u + modelIndex * kSceneModelNodeStride;
        ++nextSceneModelInstanceIndex_;
    }

    const std::size_t importedNodeCount = countModelNodes(importedMesh.hierarchy);
    if (importedNodeCount > 0 &&
        nodeOffset > std::numeric_limits<std::uint32_t>::max() -
            static_cast<std::uint32_t>(importedNodeCount - 1)) {
        throw std::runtime_error("scene model node IDs overflow 32-bit storage");
    }
    if (!playerModel && preferredRootNodeId.has_value()) {
        nextSceneModelInstanceIndex_ = std::max(
            nextSceneModelInstanceIndex_,
            modelIndex + 1u
        );
    }

    const std::uint32_t vertexOffset = static_cast<std::uint32_t>(session_.document_.mesh.vertices.size());
    const std::uint32_t indexOffset = static_cast<std::uint32_t>(session_.document_.mesh.indices.size());
    const std::uint32_t materialOffset = static_cast<std::uint32_t>(session_.document_.mesh.materials.size());
    const std::uint32_t importedMaterialCount =
        static_cast<std::uint32_t>(importedMesh.materials.size());
    const std::uint32_t partOffset = static_cast<std::uint32_t>(session_.document_.mesh.parts.size());
    const std::uint32_t boneOffset = static_cast<std::uint32_t>(session_.document_.mesh.skeletonBones.size());
    const std::uint32_t animationOffset = static_cast<std::uint32_t>(
        session_.document_.mesh.skeletalAnimations.size()
    );
    const auto appendVertex = [boneOffset](Vertex vertex) {
        for (int influenceIndex = 0; influenceIndex < 4; ++influenceIndex) {
            if (vertex.boneWeights[influenceIndex] > 0.0f) {
                vertex.boneIndices[influenceIndex] += static_cast<int>(boneOffset);
            }
        }
        return vertex;
    };
    for (const Vertex& sourceVertex : importedMesh.vertices) {
        session_.document_.mesh.vertices.push_back(appendVertex(sourceVertex));
    }
    if (importedMesh.bindPoseVertices.size() == importedMesh.vertices.size()) {
        for (const Vertex& sourceVertex : importedMesh.bindPoseVertices) {
            session_.document_.mesh.bindPoseVertices.push_back(appendVertex(sourceVertex));
        }
    } else {
        for (const Vertex& sourceVertex : importedMesh.vertices) {
            session_.document_.mesh.bindPoseVertices.push_back(appendVertex(sourceVertex));
        }
    }
    if (importedMesh.skinSourceVertices.size() == importedMesh.vertices.size()) {
        for (const Vertex& sourceVertex : importedMesh.skinSourceVertices) {
            session_.document_.mesh.skinSourceVertices.push_back(appendVertex(sourceVertex));
        }
    } else {
        for (const Vertex& sourceVertex : importedMesh.vertices) {
            session_.document_.mesh.skinSourceVertices.push_back(appendVertex(sourceVertex));
        }
    }
    for (const std::uint32_t index : importedMesh.indices) {
        session_.document_.mesh.indices.push_back(index + vertexOffset);
    }
    for (MaterialData& material : importedMesh.materials) {
        session_.document_.mesh.materials.push_back(std::move(material));
    }
    for (MeshPart part : importedMesh.parts) {
        part.firstIndex += indexOffset;
        part.materialIndex += materialOffset;
        part.nodeId += nodeOffset;
        session_.document_.mesh.parts.push_back(part);
    }
    for (SkeletonBone bone : importedMesh.skeletonBones) {
        if (bone.nodeId != std::numeric_limits<std::uint32_t>::max()) {
            bone.nodeId += nodeOffset;
        }
        session_.document_.mesh.skeletonBones.push_back(std::move(bone));
    }
    session_.document_.mesh.skinnedMeshCount += importedMesh.skinnedMeshCount;
    session_.document_.mesh.skinWeightCount += importedMesh.skinWeightCount;
    for (SkeletalAnimationClip animation : importedMesh.skeletalAnimations) {
        for (SkeletalAnimationChannel& channel : animation.channels) {
            if (channel.nodeId != std::numeric_limits<std::uint32_t>::max()) {
                channel.nodeId += nodeOffset;
            }
            if (channel.boneIndex >= 0) {
                channel.boneIndex += static_cast<std::int32_t>(boneOffset);
            }
        }
        session_.document_.mesh.skeletalAnimations.push_back(std::move(animation));
    }

    const auto remapNode = [nodeOffset, partOffset, materialOffset](
                               const auto& self,
                               ModelNode& node
                           ) -> void {
        node.nodeId += nodeOffset;
        for (std::uint32_t& partIndex : node.meshPartIndices) {
            partIndex += partOffset;
        }
        if (node.materialOverride >= 0) {
            node.materialOverride += static_cast<std::int32_t>(materialOffset);
        }
        for (ModelNode& child : node.children) {
            self(self, child);
        }
    };
    remapNode(remapNode, importedMesh.hierarchy);

    const std::uint32_t rootNodeId = importedMesh.hierarchy.nodeId;
    for (SkeletalAnimationInstance instance : importedMesh.skeletalAnimationInstances) {
        instance.rootNodeId += nodeOffset;
        instance.ownerNodeId = rootNodeId;
        instance.vertexStart += vertexOffset;
        instance.boneStart += boneOffset;
        instance.animationStart += animationOffset;
        session_.document_.mesh.skeletalAnimationInstances.push_back(std::move(instance));
    }

    if (session_.document_.mesh.hierarchy.name.empty()) {
        session_.document_.mesh.hierarchy.name = "Scene";
    }
    if (playerModel) {
        playerModelResourcePath_ = normalizedPath(path);
        playerModelAutoScale_ = playerAutoScale;
        playerModelGroundOffset_ = playerGroundOffset;
        importedMesh.hierarchy.name = "Player (" + path.filename().string() + ")";
        importedMesh.hierarchy.objectType = SceneObjectType::Player;
        session_.document_.mesh.additionalNodes.push_back(std::move(importedMesh.hierarchy));
    } else {
        session_.document_.mesh.hierarchy.children.push_back(std::move(importedMesh.hierarchy));
    }
    session_.document_.models.push_back({
        rootNodeId,
        normalizedPath(path),
        materialOffset,
        importedMaterialCount,
        playerModel,
    });
    if (playerModel) {
        configurePlayerRunAnimation();
#ifndef VULKCORE_OHOS
        playerAudio_.reset();
        if (path.filename() == "high_noon_yasuo.glb" && fixedFrameOutput_.empty()) {
            playerAudio_ = std::make_unique<PlayerAudio>(
                std::filesystem::path(VULKCORE_ASSET_DIR) / "audio/yasuo/high_noon");
        }
#endif
    }
    if (updateBounds) recalculateSceneBounds();
}

bool Renderer::createNewEmptyScene() {
    const auto path = createSceneFile();
    if (path.empty()) return false;
    if (!loadSceneResource(path)) {
        std::error_code error;
        std::filesystem::remove(path, error);
        return false;
    }
    sceneStatus_ = "Created empty scene " + pathUtf8(session_.document_.path.filename()) + ".";
    return true;
}

std::filesystem::path Renderer::createSceneFile() {
    std::error_code error;
    const auto directory = scenesDirectory_.empty()
        ? std::filesystem::current_path(error) / "scenes" : scenesDirectory_;
    if (!error) std::filesystem::create_directories(directory, error);
    if (error) {
        sceneStatusFailed_ = true;
        sceneStatus_ = "Failed to create scene directory: " + error.message();
        return {};
    }

    for (std::size_t suffix = 0; ; ++suffix) {
        const auto path = directory / (suffix == 0
            ? "Scene.scene" : "Scene_" + std::to_string(suffix) + ".scene");
        // Exclusive creation keeps both existing scenes and concurrent creations intact.
        std::FILE* file = nullptr;
#ifdef _WIN32
        const int openError = _wfopen_s(&file, path.c_str(), L"wbx");
#else
        file = std::fopen(path.c_str(), "wbx");
        const int openError = file ? 0 : errno;
#endif
        if (!file) {
            if (openError == EEXIST || std::filesystem::exists(std::filesystem::symlink_status(path, error))) {
                continue;
            }
            sceneStatusFailed_ = true;
            sceneStatus_ = "Failed to create scene file: " +
                std::error_code(openError, std::generic_category()).message();
            return {};
        }

        const bool written = std::fputs("# VulkCore scene\n", file) >= 0;
        const bool closed = std::fclose(file) == 0;
        if (written && closed) return path;

        std::filesystem::remove(path, error);
        sceneStatusFailed_ = true;
        sceneStatus_ = "Failed to write scene file: " + path.string();
        return {};
    }
}

void Renderer::discoverSceneResources() {
    scenesDirectory_ = assetsDirectory_.empty()
        ? std::filesystem::current_path() / "scenes"
        : assetsDirectory_.parent_path() / "scenes";
    sceneResourcePaths_.clear();

    const auto addScenePath = [this](const std::filesystem::path& path) {
        if (path.empty()) {
            return;
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error) || !isSceneResourcePath(path)) {
            return;
        }
        const auto existing = std::find_if(
            sceneResourcePaths_.begin(),
            sceneResourcePaths_.end(),
            [&path](const std::filesystem::path& candidate) {
                return pathsEqual(candidate, path);
            }
        );
        if (existing == sceneResourcePaths_.end()) {
            sceneResourcePaths_.push_back(path);
        }
    };

    std::error_code error;
    std::filesystem::recursive_directory_iterator iterator(
        scenesDirectory_,
        std::filesystem::directory_options::skip_permission_denied,
        error
    );
    const std::filesystem::recursive_directory_iterator end;
    for (; iterator != end && !error; iterator.increment(error)) {
        addScenePath(iterator->path());
        error.clear();
    }
    addScenePath(session_.document_.path);
    std::sort(
        sceneResourcePaths_.begin(),
        sceneResourcePaths_.end(),
        [](const std::filesystem::path& left, const std::filesystem::path& right) {
            return normalizedPath(left).string() < normalizedPath(right).string();
        }
    );
}

bool Renderer::saveSceneResource(const std::filesystem::path& path) {
    if (sceneLoad_ || mode_ != Mode::Scene) return false;
    sceneStatusFailed_ = false;
    sceneStatus_.clear();
    const bool untitled = path.empty();
    std::filesystem::path resolvedPath = untitled ? createSceneFile() : path;
    if (resolvedPath.empty()) return false;
    if (resolvedPath.is_relative()) {
        resolvedPath = resolvedPath.parent_path().empty()
            ? scenesDirectory_ / resolvedPath
            : std::filesystem::current_path() / resolvedPath;
    }
    if (resolvedPath.extension().empty()) {
        resolvedPath += ".scene";
    }
    resolvedPath = normalizedPath(resolvedPath);

    std::error_code error;
    if (!untitled && !resolvedPath.parent_path().empty()) {
        std::filesystem::create_directories(resolvedPath.parent_path(), error);
    }
    if (error) {
        sceneStatusFailed_ = true;
        sceneStatus_ = "Failed to create scene directory: " + error.message();
        return false;
    }

    try {
        sceneSnapshot(resolvedPath).save(resolvedPath);
    } catch (const std::exception& failure) {
        if (untitled) std::filesystem::remove(resolvedPath, error);
        sceneStatusFailed_ = true;
        sceneStatus_ = "Failed to save scene: " + resolvedPath.string() + " (" + failure.what() + ")";
        return false;
    }
    session_.document_.path = resolvedPath;

    discoverSceneResources();
    scenePathBuffer_.fill('\0');
    const std::string pathString = session_.document_.path.string();
    const std::size_t copyCount = std::min(pathString.size(), scenePathBuffer_.size() - 1);
    std::copy_n(pathString.data(), copyCount, scenePathBuffer_.data());
    session_.markSaved();
    sceneStatus_ = "Saved scene " + pathUtf8(session_.document_.path.filename()) + ".";
    return true;
}

void Renderer::queueStartupScene(const std::filesystem::path& path) {
    if (sceneLoad_) return;
    session_.request(SceneChange::Open, path);
}

void Renderer::advanceSceneLoad() {
    try {
        if (sceneLoad_->advance()) return;
        if (sceneLoad_->succeeded()) {
            session_.markSaved();
        }
    } catch (const std::exception& error) {
        sceneStatusFailed_ = true;
        sceneStatus_ = "Failed to load scene: " + std::string(error.what());
    }
    sceneLoad_.reset();
    // Report the original failure even if the device is lost during cleanup.
    if (sceneStatusFailed_) std::cerr << sceneStatus_ << '\n';
    if (sceneLoadApplying_ && sceneStatusFailed_) {
        clearSceneData();
        session_.markSaved();
    }
    sceneLoadApplying_ = false;
    if (sceneStatusFailed_) {
        toolUiVisible_ = true;
#ifdef VULKCORE_HAS_EFFECT_EDITOR
        selectSceneWorkspace_ = true;
#endif
    }
}

void Renderer::loadMushroomModel(const std::filesystem::path& path) {
    mushroomModelResourcePath_ = path;
    mushroomModelIndex_ = std::numeric_limits<std::size_t>::max();
    mushroomInstances_.clear();
    if (path.empty()) return;
    try {
        const auto resolved = normalizedPath(path);
        auto& cache = modelResourceCache_[resolved.string()];
        if (cache.mesh == nullptr) {
            if (!cache.error.empty()) throw std::runtime_error(cache.error);
            auto loaded = std::make_shared<MeshData>(loadModelMesh(resolved));
            if (loaded->vertices.empty() || loaded->indices.empty()) {
                throw std::runtime_error("the imported model contains no renderable triangles");
            }
            cache.mesh = std::move(loaded);
            cache.error.clear();
            discoverModelTextureResources(resolved, cache);
        }
        MeshData mesh = *cache.mesh;
        if (!mesh.hierarchy.hasBounds) throw std::runtime_error("the imported model has no bounds");
        // Traps share one static bind pose; skeletal playback metadata is not needed.
        mesh.skeletalAnimationInstances.clear();
        mushroomModelIndex_ = appendStaticModel(std::move(mesh));
    } catch (const std::exception& error) {
        const auto warning = "Mushroom model " + path.string() + ": " + error.what();
        sceneResourceWarnings_.push_back(warning);
        std::cerr << "warning: " << warning << '\n';
    }
}

void Renderer::updateMushroomInstances() {
    mushroomInstances_.clear();
    if (mushroomModelIndex_ >= forestModels_.size()) return;
    const auto& bounds = forestModels_[mushroomModelIndex_].bounds;
    const glm::vec3 pivot((bounds.minimum.x + bounds.maximum.x) * 0.5f, bounds.minimum.y,
        (bounds.minimum.z + bounds.maximum.z) * 0.5f);
    constexpr float kMushroomModelScale = 1.25f;
    for (const auto& trap : session_.simulation_.mushrooms) {
        if (trap.blastAge) continue;
        const float growth = glm::smoothstep(0.f, .35f, trap.age);
        if (growth <= 0.f) continue;
        const float yaw = std::fmod(std::abs(trap.foot.x * 12.9898f + trap.foot.z * 78.233f), 6.2831853f);
        glm::mat4 transform = glm::translate(glm::mat4(1.0f), trap.foot);
        transform = glm::rotate(transform, yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        transform = glm::scale(transform, glm::vec3(kMushroomModelScale * growth));
        transform = glm::translate(transform, -pivot);
        mushroomInstances_.push_back({mushroomModelIndex_, transform, std::size_t{0}});
    }
}

bool Renderer::loadSceneResource(const std::filesystem::path& path) {
    auto task = loadSceneSteps(path, false);
    while (task.advance()) {}
    return task.succeeded();
}

SceneLoadTask Renderer::loadSceneSteps(std::filesystem::path path, bool incremental) {
    sceneStatusFailed_ = false;
    sceneStatus_.clear();
    std::error_code error;
    const std::filesystem::path resolvedScenePath = normalizedPath(path);
    if (!std::filesystem::is_regular_file(resolvedScenePath, error)) {
        sceneStatusFailed_ = true;
        sceneStatus_ = "Scene file was not found: " + resolvedScenePath.string();
        co_return false;
    }
    const bool isTornadoScene = resolvedScenePath.filename() == "tornado.scene";

    SceneSource source;
    try {
        source = SceneSource::read(resolvedScenePath);
    } catch (const std::exception& failure) {
        sceneStatusFailed_ = true;
        sceneStatus_ = failure.what();
        co_return false;
    }
    sceneResourceWarnings_.clear();
    const auto resolveSceneAsset = [&](const std::filesystem::path& asset, AssetType type = AssetType::File) {
        return resolveScenePath(resolvedScenePath, asset, type);
    };
    const auto warnResource = [&](std::string_view label, const std::filesystem::path& asset,
                                  std::string_view detail = "file not found") {
        const auto message = std::string(label) + ": " + asset.string() + " (" +
            std::string(detail) + ")";
        if (std::find(sceneResourceWarnings_.begin(), sceneResourceWarnings_.end(), message) ==
            sceneResourceWarnings_.end()) {
            sceneResourceWarnings_.push_back(message);
            std::cerr << "warning: " << message << '\n';
        }
    };

    source.terrainPath = resolveSceneAsset(source.terrainPath, AssetType::Directory);
    const bool terrainReferenced = !source.terrainPath.empty();
    source.roadLayoutPath = resolveSceneAsset(source.roadLayoutPath, AssetType::FileOrDirectory);
    bool waterSkipped = false;
    if (!source.waterPath.empty()) {
        source.waterPath = resolveSceneAsset(source.waterPath, AssetType::Directory);
        if (!std::filesystem::is_directory(source.waterPath, error)) {
            warnResource("Water", source.waterPath, "directory not found");
            source.waterPath.clear();
            waterSkipped = true;
        }
    } else if (terrainReferenced && std::filesystem::is_directory(source.terrainPath / "terrain_water", error)) {
        source.waterPath = source.terrainPath / "terrain_water";
    }

    for (auto& model : source.modelReferences) model.path = resolveSceneAsset(model.path);
    for (auto& species : source.forestSpecies) species.model = resolveSceneAsset(species.model);
    source.playerModelPath = resolveSceneAsset(source.playerModelPath);
    source.mushroomModelPath = resolveSceneAsset(source.mushroomModelPath);
    std::vector<std::filesystem::path> modelsToPrepare;
    if (incremental) {
        const auto enqueueModel = [&](const std::filesystem::path& modelPath) {
            if (modelPath.empty() || modelResourceCache_.contains(modelPath.string())) return;
            if (!std::filesystem::is_regular_file(modelPath, error)) return;
            if (std::find(modelsToPrepare.begin(), modelsToPrepare.end(), modelPath) == modelsToPrepare.end()) {
                modelsToPrepare.push_back(modelPath);
            }
        };
        for (const auto& model : source.modelReferences) enqueueModel(model.path);
        if (source.sceneHasPlayer && terrainReferenced) enqueueModel(source.playerModelPath);
        enqueueModel(source.mushroomModelPath);
    }

    struct PreparedAssets {
        std::optional<Meadow> meadow;
        std::vector<Meadow::Model> scenery;
        std::unique_ptr<TerrainScene> terrain;
        TerrainMeshData terrainMesh;
        TerrainMeshData waterMesh;
        TerrainMeshData roadMesh;
        DecodedTexturePixels miniMap;
        std::optional<TerrainMaterialImages> terrainMaterials;
        std::optional<TerrainWaterImages> waterTextures;
        std::string waterTextureError;
        std::optional<TerrainGrassImages> grass;
        std::string terrainError;
        std::string roadLayoutError;
        std::string terrainMaterialError;
        std::string grassError;
        std::unordered_map<std::string, ModelResourceCacheEntry> models;
    };
    std::atomic<int> preparationProgress{4};
    const auto* cancelled = incremental ? &sceneLoadCancelled_ : nullptr;
    const auto inlineRoadPathCount = source.savedRoadPaths.size();
    auto prepare = [terrainPath = source.terrainPath, roadLayoutPath = source.roadLayoutPath,
                    waterPath = source.waterPath, terrainDetails = source.terrainDetails,
                    paintTrails = source.terrainMeadowShading, player = source.sceneHasPlayer,
                    models = std::move(modelsToPrepare),
                    paths = std::move(source.savedRoadPaths), &preparationProgress, cancelled]() mutable {
        const auto stopping = [cancelled] {
            return cancelled && cancelled->load(std::memory_order_relaxed);
        };
        PreparedAssets prepared;
        if (!terrainPath.empty()) {
            try {
                const auto recipe = terrainPath / "meadow.yml";
                if (!std::filesystem::exists(terrainPath / "MainField.tscb") && std::filesystem::is_regular_file(recipe)) {
                    prepared.meadow = Meadow::read(recipe);
                    prepared.terrain = TerrainScene::generateMeadow(*prepared.meadow, cancelled);
                } else {
                    prepared.terrain = TerrainScene::load(terrainPath / "MainField.tscb", terrainPath, waterPath, cancelled);
                }
                if (stopping()) return prepared;
                preparationProgress.store(20, std::memory_order_relaxed);
                prepared.terrainMesh = prepared.terrain->buildMesh({}, cancelled);
                if (stopping()) return prepared;
                prepared.waterMesh = prepared.terrain->buildWaterMesh({}, cancelled);
                if (stopping()) return prepared;
                if (kWaterRenderingEnabled && !prepared.waterMesh.indices.empty()) {
                    try {
                        prepared.waterTextures = decodeTerrainWater(terrainPath);
                    } catch (const std::exception& error) {
                        prepared.waterTextureError = error.what();
                    }
                }
                if (stopping()) return prepared;
                if (!roadLayoutPath.empty()) {
                    try {
                        auto imported = loadTerrainRoadLayout(roadLayoutPath, cancelled);
                        if (stopping()) return prepared;
                        if (imported.empty()) {
                            prepared.roadLayoutError = "contains no NavigationMeshRoad rails";
                        }
                        paths.insert(paths.end(), std::make_move_iterator(imported.begin()),
                            std::make_move_iterator(imported.end()));
                    } catch (const std::exception& roadError) {
                        prepared.roadLayoutError = roadError.what();
                    }
                }
                if (paintTrails && !prepared.meadow) {
                    prepared.terrain->setRoadLayout(std::move(paths), cancelled);
                } else {
                    prepared.roadMesh = prepared.terrain->buildRoadMesh(std::move(paths), cancelled);
                }
                if (!stopping() && !roadLayoutPath.empty() && prepared.roadLayoutError.empty() &&
                    !prepared.terrain->hasRoadLayout()) {
                    prepared.roadLayoutError = "no road surface overlaps the loaded terrain";
                }
                if (player && !prepared.meadow && !stopping()) {
                    prepared.miniMap = bakeMiniMap(*prepared.terrain, cancelled);
                }
                if (prepared.meadow && !stopping()) {
                    prepared.scenery = prepared.meadow->populate(*prepared.terrain);
                } else if (!stopping()) {
                    try {
                        prepared.terrainMaterials = decodeTerrainMaterials(*prepared.terrain, terrainPath, cancelled);
                    } catch (const std::exception& materialError) {
                        prepared.terrainMaterialError = materialError.what();
                    }
                }
            } catch (const std::exception& terrainError) {
                prepared.terrain.reset();
                prepared.terrainError = terrainError.what();
            }
        }
        preparationProgress.store(36, std::memory_order_relaxed);
        for (std::size_t i = 0; i < models.size(); ++i) {
            if (stopping()) return prepared;
            auto& model = prepared.models[models[i].string()];
            try {
                auto mesh = std::make_shared<MeshData>(loadModelMesh(models[i]));
                if (mesh->vertices.empty() || mesh->indices.empty()) {
                    throw std::runtime_error("the imported model contains no renderable triangles");
                }
                model.mesh = std::move(mesh);
            } catch (const std::exception& modelError) {
                model.error = modelError.what();
            }
            preparationProgress.store(36 + static_cast<int>(16 * (i + 1) / models.size()),
                                      std::memory_order_relaxed);
        }
        preparationProgress.store(52, std::memory_order_relaxed);
        if (prepared.terrain && prepared.terrain->grassTileCount() != 0 && !stopping()) {
            try {
                if (prepared.meadow) {
                    auto& grass = prepared.grass.emplace();
                    grass.images[0] = std::move(prepared.meadow->cover);
                } else {
                    prepared.grass = decodeTerrainGrass(terrainPath, terrainDetails);
                }
                if (prepared.grass && !prepared.meadow) {
                    auto cover = prepared.terrain->bakeGrassSurface(cancelled);
                    prepared.grass->groundCover = {std::move(cover.pixels), cover.width, cover.height, 1};
                }
            } catch (const std::exception& grassError) {
                prepared.grassError = grassError.what();
            }
        }
        return prepared;
    };

    PreparedAssets assets;
    if (incremental) {
        auto preparation = std::async(std::launch::async, std::move(prepare));
        while (preparation.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            co_yield preparationProgress.load(std::memory_order_relaxed);
        }
        assets = preparation.get();
        co_yield 65;
    } else {
        assets = prepare();
    }
    if (!assets.terrainError.empty()) warnResource("Terrain", source.terrainPath, assets.terrainError);
    if (!assets.roadLayoutError.empty()) warnResource("Road layout", source.roadLayoutPath, assets.roadLayoutError);
    if (!assets.terrainMaterialError.empty()) {
        warnResource("Terrain material library", source.terrainPath, assets.terrainMaterialError);
    }
    if (!assets.grassError.empty()) warnResource("Terrain grass resources", source.terrainPath / "source", assets.grassError);
    for (auto& [modelPath, entry] : assets.models) {
        if (entry.mesh) discoverModelTextureResources(modelPath, entry);
        modelResourceCache_.try_emplace(modelPath, std::move(entry));
    }

    if (incremental) sceneLoadApplying_ = true;
    clearSceneData(false);
    if (assets.terrainMaterials) {
        const auto& images = *assets.terrainMaterials;
        if (!images.missingIds.empty()) {
            std::cerr << "Terrain material library is missing " << images.missingIds.size() << " IDs:";
            for (const auto id : images.missingIds) std::cerr << ' ' << static_cast<unsigned>(id);
            std::cerr << '\n';
        }
        if (images.maps.layers != 0) {
            try {
                auto albedo = std::make_unique<Texture>(*gpu_.frames.context_, images.albedo, true, images.albedoColorSpace);
                auto maps = std::make_unique<Texture>(*gpu_.frames.context_, images.maps, true, TextureColorSpace::Linear,
                    VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, false);
                gpu_.uploads.terrainAlbedoLayers_ = std::move(albedo);
                gpu_.uploads.terrainMaterialMaps_ = std::move(maps);
                gpu_.uploads.terrainRoadMaterialLayers_ = images.roadMaterialLayers;
                gpu_.uploads.terrainMeadowRockLayers_ = images.meadowRockLayers;
            } catch (const std::exception& error) {
                warnResource("Terrain material textures", source.terrainPath, error.what());
            }
        }
        if (gpu_.uploads.terrainMaterialMaps_ && !images.macroAlbedo.rgba.empty()) {
            try {
                constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                gpu_.uploads.terrainMacroAlbedo_ = std::make_unique<Texture>(*gpu_.frames.context_, images.macroAlbedo, false,
                    TextureColorSpace::Linear, clamp, clamp);
                std::cerr << "Terrain macro albedo: " << images.macroAlbedo.width
                          << 'x' << images.macroAlbedo.height << '\n';
            } catch (const std::exception& error) {
                warnResource("Terrain macro albedo", source.terrainPath, error.what());
            }
        }
        if (gpu_.uploads.terrainMacroAlbedo_ && !images.rockCoverage.rgba.empty()) {
            try {
                constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                gpu_.uploads.terrainRockCoverage_ = std::make_unique<Texture>(*gpu_.frames.context_, images.rockCoverage, false,
                    TextureColorSpace::Linear, clamp, clamp);
            } catch (const std::exception& error) {
                warnResource("Terrain rock coverage", source.terrainPath, error.what());
            }
        }
        std::cerr << "Terrain material maps: " << assets.terrain->materialTileCount() << " valid, "
                  << (gpu_.uploads.terrainMaterialMaps_ ? images.maps.layers : 0) << " renderable\n";
    }
    playerSpawnPosition_ = source.playerSpawnPosition;
    playerClickToMove_ = source.sceneClickToMove;
    const std::span<const int> maps = gpu_.uploads.terrainMaterialMaps_ && assets.terrainMaterials
        ? std::span<const int>(assets.terrainMaterials->layerForTile) : std::span<const int>{};
    const auto assemble = [&] {
        std::size_t firstUnmappedMaterial = std::numeric_limits<std::size_t>::max();
        const auto markMissingMaterialSlots = [&] {
            // Saved material overrides use positional indices. The slots owned by
            // a missing resource cannot be reconstructed from its path alone.
            firstUnmappedMaterial = std::min(firstUnmappedMaterial, session_.document_.mesh.materials.size());
        };
        for (const auto& modelReference : source.modelReferences) {
            const auto& modelPath = modelReference.path;
            if (!std::filesystem::is_regular_file(modelPath, error)) {
                warnResource("Model", modelPath);
            } else if (importModelResource(modelPath, modelReference.rootNodeId, false, false)) {
                continue;
            } else {
                warnResource("Model", modelPath, resourceImportStatus_);
            }

            markMissingMaterialSlots();
            // Reserve the skipped instance's range so legacy unnumbered models
            // keep their node IDs and cannot receive its transforms or removals.
            if (modelReference.rootNodeId) {
                const auto modelIndex = (*modelReference.rootNodeId - 1u) / kSceneModelNodeStride;
                nextSceneModelInstanceIndex_ = std::max(nextSceneModelInstanceIndex_, modelIndex + 1u);
            } else {
                ++nextSceneModelInstanceIndex_;
            }
        }

        const bool playerModelMissing = !source.playerModelPath.empty() &&
            !std::filesystem::is_regular_file(source.playerModelPath, error);
        if (playerModelMissing) warnResource("Player model", source.playerModelPath);
        if (terrainReferenced && !assets.terrain) markMissingMaterialSlots();

        if (assets.terrain) {
            try {
                if (!assets.meadow) physicsWorld_->setTerrain(assets.terrainMesh);
                if (!assets.meadow) assets.terrainMesh.selectMaterialTiles(maps);
                appendTerrainToScene(assets.terrainMesh);
                terrainMeadowShading_ = source.terrainMeadowShading && !assets.meadow;
                if (terrainMeadowShading_) {
                    const auto meadow = (assetsDirectory_.empty() ? locateAssetsDirectory() : assetsDirectory_) / "anime_meadow";
                    auto& surface = session_.document_.mesh.materials.back();
                    surface.texturePath = meadow / "rock.png";
                    surface.normalTexturePath = meadow / "rockface.png";
                    grassCoverage_.setMeadowShading(true);
                }
                if (assets.meadow) {
                    // The render mesh already owns its copy, so additional triangles are collision-only.
                    Meadow::appendColliders(assets.terrainMesh, assets.scenery);
                    physicsWorld_->setTerrain(assets.terrainMesh);
                    auto& surface = session_.document_.mesh.materials.back();
                    surface.name = "Meadow / trail and slopes";
                    surface.shaderConfiguration.shader(ShaderStage::Fragment) = "shader_meadow_ground.frag";
                    if (auto* node = findSceneNodeById(session_.document_.mesh, kTerrainSceneNodeId)) {
                        node->name = "Meadow terrain";
                    }
                }
                assets.terrainMesh = {};
                if (waterSkipped) markMissingMaterialSlots();
                appendWaterToScene(assets.waterMesh);
                assets.waterMesh = {};
                terrainScene_ = std::move(assets.terrain);
                if (!terrainScene_->hasRoadLayout()) {
                    session_.roadPaint_ = std::move(source.savedRoadPaint);
                    ochreDirtRatio_ = source.savedOchreDirtRatio;
                }
                terrainResourcePath_ = source.terrainPath;
                roadLayoutPath_ = source.roadLayoutPath;
                inlineRoadPathCount_ = inlineRoadPathCount;
                if (terrainScene_->hasRoadLayout()) {
                    std::cerr << "Loaded " << terrainScene_->roadPaths().size() << " road centerlines"
                              << (terrainMeadowShading_ ? " painted on terrain" : "") << '\n';
                }
                waterResourcePath_ = source.waterPath;
                if (source.sceneHasPlayer) {
#ifdef VULKCORE_OHOS
                    constexpr bool useClickToMove = false;
#else
                    const bool useClickToMove = playerClickToMove_;
#endif
                    playerController_.reset(*terrainScene_, *physicsWorld_, playerSpawnPosition_, useClickToMove);
                    playerController_.setMoveSpeedMultiplier(source.playerMoveSpeedMultiplier);
                    if (source.playerCameraFollowDistance) {
                        playerController_.setCameraFollowDistance(*source.playerCameraFollowDistance);
                    }
                    if (source.playerCameraHeight) {
                        playerController_.setCameraHeight(*source.playerCameraHeight);
                    }
                    if (assets.meadow) {
                        playerController_.setFollowCameraAngles(glm::radians(assets.meadow->openingPitchDegrees),
                            glm::radians(assets.meadow->openingYawDegrees));
                    }
                    if (source.playerModelPath.empty()) {
                        appendPlayerToScene();
                    } else if (playerModelMissing) {
                        markMissingMaterialSlots();
                    } else if (!importModelResource(source.playerModelPath, std::nullopt, true, false)) {
                        warnResource("Player model", source.playerModelPath, resourceImportStatus_);
                        markMissingMaterialSlots();
                    }
                    appendGrassToScene(*terrainScene_, source.terrainDetails);
                }
                if (assets.meadow) {
                    std::cerr << "Generated meadow disc with shared grass cover\n";
                } else {
                    std::cerr << "Loaded BOTW terrain: " << terrainScene_->tileCount()
                              << " tiles in " << terrainScene_->chunks().size()
                              << " chunks, " << terrainScene_->waterTileCount()
                              << " water tiles, " << terrainScene_->grassTileCount() << " grass map tiles\n";
                }
            } catch (const std::exception& terrainError) {
                throw std::runtime_error("Failed to load scene terrain: " + std::string(terrainError.what()));
            }
        }

        recalculateSceneBounds();
        if (source.sceneHasSun) createSunMesh();
        if (terrainScene_ && !source.sceneHasPlayer) {
            // Keep the authored material indices for terrain-only scenes.
            appendGrassToScene(*terrainScene_, source.terrainDetails);
        }
        appendRoadToScene(assets.roadMesh);
        assets.roadMesh = {};
        if (terrainScene_ && assets.meadow) {
            for (auto& batch : assets.scenery) {
                const auto model = appendStaticModel(std::move(batch.mesh));
                for (const auto& transform : batch.instances) {
                    forestInstances_.push_back({model, transform, std::nullopt});
                }
            }
            std::cerr << "Meadow scenery: " << forestInstances_.size() << " instances from "
                      << assets.scenery.size() << " procedural meshes\n";
        }
        if (terrainScene_ && playerController_.active() && source.forestPatch) {
            forestPatch_ = source.forestPatch;
            forestSpecies_ = std::move(source.forestSpecies);
            buildForest(*terrainScene_);
        }
        if (terrainScene_ && terrainMeadowShading_ && source.terrainDetails) {
            const auto directory = (assetsDirectory_.empty() ? locateAssetsDirectory() : assetsDirectory_) / "anime_meadow";
            try {
                const auto spawn = source.playerSpawnPosition.value_or(glm::vec3(0));
                auto mesh = meadowDetails_.load(Meadow::readSettings(directory / "meadow.yml"), {spawn.x, spawn.z});
                meadowDetailModel_ = appendStaticModel(std::move(mesh));
                grassCoverage_.setMeadowFlowers(true);
            } catch (const std::exception& error) {
                warnResource("Meadow details", directory, error.what());
            }
        }
        if (!source.mushroomModelPath.empty()) {
            std::error_code mushroomError;
            if (!std::filesystem::is_regular_file(source.mushroomModelPath, mushroomError)) {
                warnResource("Mushroom model", source.mushroomModelPath);
            } else {
                loadMushroomModel(source.mushroomModelPath);
            }
        }
        return firstUnmappedMaterial;
    };
    std::size_t firstUnmappedMaterial;
    try {
        if (incremental) {
            // Only the loading UI renders while the worker owns scene geometry and physics.
            auto assembly = std::async(std::launch::async, assemble);
            while (assembly.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                co_yield 68;
            }
            firstUnmappedMaterial = assembly.get();
        } else {
            firstUnmappedMaterial = assemble();
        }
        // Texture uploads share the graphics queue and command pool with
        // loading frames. Only the render thread may submit them.
        if (terrainScene_) {
            gpu_.usesRoadMesh = terrainScene_->hasRoadLayout();
            if (!assets.miniMap.rgba.empty()) {
                constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                miniMapTexture_ = std::make_unique<Texture>(*gpu_.frames.context_, assets.miniMap, false,
                    TextureColorSpace::Srgb, clamp, clamp);
                miniMapZoom_ = gpu_.usesRoadMesh ? 3.0f : 1.0f;
                assets.miniMap = {};
            }
        }
    } catch (const std::exception& error) {
        sceneStatusFailed_ = true;
        sceneStatus_ = error.what();
        co_return false;
    }
    if (!assets.waterTextureError.empty()) {
        warnResource("Terrain water textures", source.terrainPath / "source", assets.waterTextureError);
    }
    if (assets.waterTextures) {
        try {
            constexpr auto clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            auto palette = std::make_unique<Texture>(*gpu_.frames.context_, assets.waterTextures->palette,
                true, TextureColorSpace::Linear, clamp, clamp, false);
            auto waves = std::make_unique<Texture>(*gpu_.frames.context_, assets.waterTextures->waves,
                true, TextureColorSpace::Linear);
            gpu_.uploads.terrainWaterPalette_ = std::move(palette);
            gpu_.uploads.terrainWaterWaves_ = std::move(waves);
        } catch (const std::exception& error) {
            warnResource("Terrain water textures", source.terrainPath / "source", error.what());
        }
        assets.waterTextures.reset();
    }
    if (source.terrainDetails) {
        grassCoverage_.setTerrainDetails({});
        if (assets.terrainMaterials) {
            grassCoverage_.setDetailSurfaceMaterials(assets.terrainMaterials->detailMaterials);
        }
    }
    if (assets.grass) {
        if (!assets.grass->detailWarning.empty()) {
            warnResource("Terrain detail textures", source.terrainPath / "source", assets.grass->detailWarning);
        }
        try {
            auto upload = uploadTerrainGrass(std::move(*assets.grass));
            while (upload.advance()) {
                if (incremental) co_yield 69 + upload.progress();
            }
        } catch (const std::exception& error) {
            warnResource("Terrain grass resources", source.terrainPath / "source", error.what());
        }
    }
    if (incremental) co_yield 75;

    session_.document_.path = resolvedScenePath;
    skyboxEnabled_ = source.sceneHasSkybox.value_or(resolvedScenePath.filename() == "game.scene");
    grassHeightScale_ = source.grassHeightScale;
    terrainDetailsEnabled_ = source.terrainDetails;
    grassGrowth_ = source.grassGrowth;
    skyboxTexturePath_ = resolveScenePath(resolvedScenePath, std::u8string(source.skyboxImage.begin(), source.skyboxImage.end()));
    if (skyboxEnabled_) {
        createSkyboxTexture();
        if (!skyboxTexturePath_.empty() && !gpu_.uploads.skyboxTexture_) {
            warnResource("Skybox", skyboxTexturePath_, "texture could not be loaded, using procedural sky");
        }
    } else {
        gpu_.uploads.skyboxTexture_.reset();
    }
    if (incremental) co_yield 77;
    if (source.settingsValid) {
        applySceneSettings(source.settings, firstUnmappedMaterial);
    } else {
        sceneResourceWarnings_.push_back("Invalid transform settings in " + session_.document_.path.string());
        std::cerr << "warning: " << sceneResourceWarnings_.back() << '\n';
    }
    if (!source.placementLayoutPath.empty()) {
        source.placementLayoutPath = resolveSceneAsset(source.placementLayoutPath);
        try {
            loadPlacementLayout(source.placementLayoutPath);
        } catch (const std::exception& failure) {
            warnResource("Scene placements", source.placementLayoutPath, failure.what());
            refreshPlacementInstances();
        }
    } else if (terrainDetailsEnabled_ || terrainMeadowShading_) {
        refreshPlacementInstances();
    }
    session_.document_.attachments = std::move(source.attachments);
    if (incremental) co_yield 79;
    for (auto& material : session_.document_.mesh.materials) {
        bool shaderMissing = false;
        for (const auto& shaderName : material.shaderConfiguration.shaderNames) {
            if (shaderName.empty()) continue;
            const auto shaderPath = std::filesystem::path(kShaderBinaryDirectory) / (shaderName + ".spv");
            if (!std::filesystem::is_regular_file(shaderPath, error)) {
                warnResource("Shader", shaderPath);
                shaderMissing = true;
            }
        }
        if (shaderMissing) {
            // Fall back as a set so the remaining custom stages have a compatible interface.
            material.shaderConfiguration = {};
        }
    }
    for (const auto& resource : session_.document_.models) {
        if (!resource.playerModel) {
            const auto capsule = source.characterCapsules.find(resource.rootNodeId);
            session_.configureCharacterCollision(resource.rootNodeId, resource.path,
                capsule == source.characterCapsules.end() ? std::nullopt : std::optional{capsule->second});
            if (!session_.document_.characterCapsules.contains(resource.rootNodeId) &&
                std::find(source.gravityNodeIds.begin(), source.gravityNodeIds.end(),
                    resource.rootNodeId) != source.gravityNodeIds.end()) {
                session_.simulation_.gravity.try_emplace(resource.rootNodeId);
            }
            if (auto patrol = source.savedPatrols.find(resource.rootNodeId); patrol != source.savedPatrols.end()) {
                session_.document_.patrols.emplace(resource.rootNodeId, std::move(patrol->second));
            }
        }
        const auto saved = source.savedAnimations.find(resource.rootNodeId);
        if (saved == source.savedAnimations.end()) continue;
        if (auto* animation = sceneAnimation(resource.rootNodeId)) {
            const auto& settings = saved->second;
            const auto index = std::min(settings.clipIndex, animation->animationCount - 1);
            animation->activeClip = session_.document_.mesh.skeletalAnimations[animation->animationStart + index].name == settings.clipName
                ? index : findAnimationClip(session_.document_.mesh, *animation, settings.clipName).value_or(index);
            animation->enabled = settings.enabled != 0;
            animation->looping = settings.looping != 0;
            animation->playing = settings.playing != 0;
            animation->playbackSpeed = std::clamp(settings.speed, -4.0f, 4.0f);
            animation->settingsEdited = true;
        }
    }
    if (playerSkillEffects_[static_cast<std::size_t>(PlayerSkill::Q)]) {
        auto& materials = session_.document_.mesh.materials;
        sword_.material = static_cast<std::uint32_t>(materials.size());
        auto& face = materials.emplace_back();
        face.name = "Sword cut interior";
        face.doubleSided = true;
    }
    const auto prepareInitialView = [&] {
        recalculateSceneBounds();
        if (terrainScene_) {
            if (playerController_.active()) updatePlayerCamera();
            updateGrassCoverage();
        }
    };
    if (incremental) {
        auto view = std::async(std::launch::async, prepareInitialView);
        while (view.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            co_yield 79;
        }
        view.get();
    } else {
        recalculateSceneBounds();
    }
    configureHdrComposition();
    auto pipelines = prepareScenePipelines(incremental);
    while (pipelines.advance()) co_yield 80;
    if (isTornadoScene) {
        createTornadoPreview();
    }
    if (terrainScene_) {
        // A game scene starts with a single continuous camera view. The
        // editor's post-process split preview is not part of gameplay.
        postProcessSplitView_ = false;
    }
    createParticleTextures();
    for (const auto& [nodeId, system] : particleSystems_) {
        const auto& settings = system.settings();
        if (!settings.texturePath.empty() && !gpu_.uploads.particleTextures_.contains(nodeId)) {
            warnResource("Particle texture", settings.texturePath, "texture could not be loaded");
        }
    }
    if (incremental) co_yield 82;
    auto buffers = createVertexBufferSteps();
    while (buffers.advance()) {
        if (incremental) co_yield 82;
    }
    gpu_.commitMesh(session_.document_.mesh.indices);
    if (incremental) co_yield 83;
    gpu_.clearMaterialResources();
    auto materials = createMaterialTextureSteps(incremental);
    while (materials.advance()) {
        co_yield 83 + materials.progress() * 16 / 100;
    }
    bindSceneMaterials();
    const auto checkTexture = [&](const char* label, const std::filesystem::path& texturePath,
                                  const EmbeddedTextureData& embedded) {
        if (!texturePath.empty() && embedded.empty() &&
            !std::filesystem::is_regular_file(texturePath, error)) {
            warnResource(label, texturePath);
        }
    };
    for (const auto& material : session_.document_.mesh.materials) {
        checkTexture("Base color texture", material.texturePath, material.embeddedTexture);
        checkTexture("Normal texture", material.normalTexturePath, material.embeddedNormalTexture);
        checkTexture("Specular texture", material.specularTexturePath, material.embeddedSpecularTexture);
    }
    discoverSceneResources();
    scenePathBuffer_.fill('\0');
    const std::string pathString = session_.document_.path.string();
    const std::size_t copyCount = std::min(pathString.size(), scenePathBuffer_.size() - 1);
    std::copy_n(pathString.data(), copyCount, scenePathBuffer_.data());
    editor_.clearSelection();
    selectedResourceType_ = ResourceSelectionType::Model;
    selectedResourceMaterialIndex_ = -1;
    updateBoundingBoxVertices();
    discoverModelResources();
    if (incremental) {
        sceneLoadApplying_ = false;
        co_yield 100;
    }
#ifndef VULKCORE_OHOS
    if (assets.meadow && terrainScene_ && fixedFrameOutput_.empty()) {
        const auto track = terrainResourcePath_ / "meadow.mp3";
        auto music = std::make_unique<PlayerAudio>();
        if (music->playMusic(track)) sceneMusic_ = std::move(music);
        else warnResource("Meadow music", track, "cannot start playback");
    }
#endif
    lastFrameElapsedSeconds_ = std::chrono::duration<float>(
        std::chrono::steady_clock::now() - startTime_
    ).count();
    sceneStatus_ = "Loaded scene " + pathUtf8(session_.document_.path.filename()) + ".";
    co_return true;
}

void Renderer::loadResourceSettings() {
    // Models are scene content now. Start with a blank scene instead of
    // implicitly importing the compile-time demo model or legacy ini entry.
    session_.document_.models.clear();
    session_.document_.path.clear();
    sceneStatus_.clear();
    sceneStatusFailed_ = false;

    modelImportPathBuffer_.fill('\0');
    scenePathBuffer_.fill('\0');
}

void Renderer::applySceneSettings(SceneSettings& parsed, std::size_t firstUnmappedMaterial) {
    if (!parsed.present.cameraPosition) parsed.cameraPosition = cameraPosition_;
    if (!parsed.present.ambientLightColor) parsed.ambientLightColor = ambientLightColor_;
    if (!parsed.present.ambientLightIntensity) parsed.ambientLightIntensity = ambientLightIntensity_;
    if (!parsed.present.sunLightDirection) parsed.sunLightDirection = sunLightDirection_;
    if (!parsed.present.sunLightColor) parsed.sunLightColor = sunLightColor_;
    if (!parsed.present.sunLightIntensity) parsed.sunLightIntensity = sunLightIntensity_;
    if (!parsed.present.postProcess) {
        parsed.postProcessEffect = postProcessEffect_;
        parsed.postProcessStrength = postProcessStrength_;
        parsed.postProcessParameter = postProcessParameter_;
        parsed.postProcessSplitPosition = postProcessSplitPosition_;
        parsed.postProcessSplitView = postProcessSplitView_;
    }
    session_.document_.extraRecords = std::move(parsed.extraRecords);
    sceneResourceWarnings_.insert(sceneResourceWarnings_.end(), parsed.warnings.begin(), parsed.warnings.end());
    session_.document_.removed.clear();
    for (const SceneSettings::PendingRemovedNode& removed : parsed.pendingRemovedNodes) {
        if (!removeSceneNodeById(removed.nodeId) && removed.nodeId >= kParticleSceneNodeBase) {
            // Generated objects can be created after this pass. Missing imported
            // instances are already absent and their IDs can be reused later.
            session_.document_.removed.insert(removed.nodeId);
        }
    }

    ambientLightColor_ = glm::clamp(parsed.ambientLightColor, glm::vec3(0.0f), glm::vec3(1.0f));
    effectCamera_ = !playerController_.active() && !parsed.transition.enabled ? parsed.effectCamera : std::nullopt;
    previousSceneCamera_.reset();
    cameraPosition_ = !effectCamera_ && glm::length(parsed.cameraPosition) < 0.05f
        ? glm::vec3(0.0f, 0.0f, 4.0f)
        : parsed.cameraPosition;
    hdrSettings_ = parsed.hdr;
    distanceFogSettings_ = parsed.fog;
    authoredView_ = parsed.authored;
    cameraOrbitDragging_ = false;
    if (parsed.authored.enabled) cameraTarget_ = parsed.authored.target;
    if (effectCamera_) cameraTarget_ = parsed.effectCameraTarget;
    transitionSettings_ = parsed.transition;
    transitionPlayer_ = {};
    transitionPlayer_.loop = parsed.transition.autoplay;
    transitionCameraStart_ = cameraPosition_;
    transitionCameraBaseDistance_ = glm::distance(cameraTarget_, cameraPosition_);
    transitionCameraDistance_ = transitionCameraBaseDistance_;
    transitionCameraOffset_ = 0.0f;
    transitionCameraFov_ = parsed.authored.fov;
    transitionHeld_ = false;
    // A loaded scene may replace the camera while another scene was already
    // active. Reinitialize the roll once for the new saved camera position;
    // subsequent position edits remain continuous through updateCameraBasis().
    cameraBasisInitialized_ = false;
    ambientLightIntensity_ = std::clamp(parsed.ambientLightIntensity, 0.0f, 4.0f);
    sunLightDirection_ = parsed.sunLightDirection;
    if (glm::length(sunLightDirection_) < 0.001f) {
        sunLightDirection_ = glm::vec3(0.45f, 0.55f, 0.75f);
    } else {
        sunLightDirection_ = glm::normalize(sunLightDirection_);
    }
    sunLightColor_ = glm::clamp(parsed.sunLightColor, glm::vec3(0.0f), glm::vec3(1.0f));
    sunLightIntensity_ = std::clamp(parsed.sunLightIntensity, 0.0f, 4.0f);
    postProcessEffect_ = std::min<std::uint32_t>(
        parsed.postProcessEffect, static_cast<std::uint32_t>(kPostProcessDemos.size() - 1)
    );
    postProcessStrength_ = std::clamp(parsed.postProcessStrength, 0.0f, 2.0f);
    postProcessParameter_ = std::clamp(parsed.postProcessParameter, 0.0f, 1.0f);
    postProcessSplitPosition_ = std::clamp(parsed.postProcessSplitPosition, 0.1f, 0.9f);
    postProcessSplitView_ = parsed.postProcessSplitView != 0;
    for (SceneSettings::PendingParticleSystem& pending : parsed.pendingParticleSystems) {
        if (session_.document_.removed.contains(pending.nodeId) ||
            (pending.nodeId >= kLegacyPlayerEffectNodeBase && pending.nodeId < kTornadoPreviewNodeId)) {
            continue;
        }
        ModelNode* node = findSceneNodeById(session_.document_.mesh, pending.nodeId);
        if (!node) {
            if (particleSystems_.size() >= kMaximumParticleSystems) {
                continue;
            }
            ModelNode particleNode;
            particleNode.name = "Particle System " + std::to_string(pending.nodeId);
            particleNode.nodeId = pending.nodeId;
            particleNode.objectType = SceneObjectType::ParticleSystem;
            session_.document_.mesh.additionalNodes.push_back(std::move(particleNode));
            node = &session_.document_.mesh.additionalNodes.back();
        }
        if (node && node->objectType != SceneObjectType::ParticleSystem) continue;
        if (!particleSystems_.contains(pending.nodeId) &&
            particleSystems_.size() >= kMaximumParticleSystems) {
            continue;
        }
        auto [systemIt, inserted] = particleSystems_.try_emplace(pending.nodeId);
        (void)inserted;
        systemIt->second.setSettings(pending.settings);
        if (pending.settings.enabled && pending.settings.playOnAwake) {
            systemIt->second.restart();
        } else {
            systemIt->second.stop();
        }
    }
    for (const auto& effect : parsed.pendingRealtimeEffects) {
        if (session_.document_.removed.contains(effect.id)) continue;
        auto path = resolveScenePath(session_.document_.path, std::u8string(effect.path.begin(), effect.path.end()));
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error) && std::filesystem::path(effect.path).is_relative()) {
            const auto legacy = normalizedPath(effect.path);
            if (std::filesystem::is_regular_file(legacy, error)) path = legacy;
        }
        try {
            if (effect.skillIndex && playerSkillEffects_[*effect.skillIndex]) {
                throw std::runtime_error("Player skill key is already bound.");
            }
            loadRealtimeEffect(effect.id, path, effect.autoPlay, effect.loop);
            if (effect.skillIndex) playerSkillEffects_[*effect.skillIndex] = effect.skill;
        } catch (const std::exception& error) {
            const auto message = "Realtime effect: " + path.string() + " (" + error.what() + ")";
            sceneResourceWarnings_.push_back(message);
            std::cerr << "warning: " << message << '\n';
        }
    }
    for (SceneSettings::PendingMaterial& pending : parsed.pendingMaterials) {
        if (pending.materialIndex >= firstUnmappedMaterial) continue;
        pending.material.baseColor = glm::clamp(
            pending.material.baseColor,
            glm::vec4(0.0f),
            glm::vec4(1.0f)
        );
        pending.material.metallic = std::clamp(pending.material.metallic, 0.0f, 1.0f);
        pending.material.roughness = std::clamp(pending.material.roughness, 0.04f, 1.0f);
        pending.material.opacity = std::clamp(pending.material.opacity, 0.0f, 1.0f);
        pending.material.emissionColor = glm::clamp(
            pending.material.emissionColor,
            glm::vec3(0.0f),
            glm::vec3(1.0f)
        );
        pending.material.emissionStrength = std::clamp(
            pending.material.emissionStrength,
            0.0f,
            20.0f
        );
        if (glm::length(pending.material.waterShaderSettings.flowDirection) < 0.001f) {
            pending.material.waterShaderSettings.flowDirection = glm::vec2(0.0f, 1.0f);
        }
        pending.material.waterShaderSettings.flowSpeed = std::clamp(
            pending.material.waterShaderSettings.flowSpeed, 0.0f, 4.0f);
        pending.material.waterShaderSettings.flowStrength = std::clamp(
            pending.material.waterShaderSettings.flowStrength, 0.0f, 4.0f);
        pending.material.waterShaderSettings.flowTurbulence = std::clamp(
            pending.material.waterShaderSettings.flowTurbulence, 0.0f, 1.0f);
        pending.material.waterShaderSettings.waveScale = std::clamp(
            pending.material.waterShaderSettings.waveScale, 0.1f, 8.0f);
        pending.material.waterShaderSettings.waveHeight = std::clamp(
            pending.material.waterShaderSettings.waveHeight, 0.0f, 0.2f);
        if (pending.materialIndex < session_.document_.mesh.materials.size()) {
            // Older material records predate the normal/specular texture
            // fields. Preserve the imported defaults unless a separate
            // material_textures record explicitly overrides them.
            const MaterialData& importedMaterial = session_.document_.mesh.materials[pending.materialIndex];
            pending.material.alphaCutoff = importedMaterial.alphaCutoff;
            pending.material.embeddedAlphaMask = importedMaterial.embeddedAlphaMask;
            if (pending.keepEmbeddedBaseColor) {
                pending.material.embeddedTexture = importedMaterial.embeddedTexture;
            }
            if (pending.material.normalTexturePath.empty() &&
                pending.material.embeddedNormalTexture.empty()) {
                pending.material.normalTexturePath = importedMaterial.normalTexturePath;
                pending.material.embeddedNormalTexture = importedMaterial.embeddedNormalTexture;
            }
            if (pending.material.specularTexturePath.empty() &&
                pending.material.embeddedSpecularTexture.empty()) {
                pending.material.specularTexturePath = importedMaterial.specularTexturePath;
                pending.material.embeddedSpecularTexture = importedMaterial.embeddedSpecularTexture;
            }
            session_.document_.mesh.materials[pending.materialIndex] = pending.material;
        } else if (pending.materialIndex == session_.document_.mesh.materials.size()) {
            session_.document_.mesh.materials.push_back(std::move(pending.material));
        }
    }
    for (const SceneSettings::MaterialEffect& effect : parsed.materialEffects) {
        if (effect.index >= firstUnmappedMaterial || effect.index >= session_.document_.mesh.materials.size()) continue;
        auto& material = session_.document_.mesh.materials[effect.index];
        const auto& source = effect.settings;
        material.drawBackFacesFirst = source.drawBackFacesFirst;
        material.depthLessEqual = source.depthLessEqual;
        material.samplesOpaqueScene = source.samplesOpaqueScene;
        material.transitionOpacity = source.transitionOpacity;
        material.transitionVisibleFrom = source.transitionVisibleFrom;
        material.transitionVisibleUntil = source.transitionVisibleUntil;
        material.customParameters = source.customParameters;
        material.shaderParameters0 = source.shaderParameters0;
        material.shaderParameters1 = source.shaderParameters1;
    }
    for (const SceneSettings::PendingMaterialTextures& pending : parsed.pendingMaterialTextures) {
        if (pending.materialIndex >= firstUnmappedMaterial ||
            pending.materialIndex >= session_.document_.mesh.materials.size()) {
            continue;
        }
        MaterialData& material = session_.document_.mesh.materials[pending.materialIndex];
        material.normalTexturePath = pending.normalTexturePath;
        material.specularTexturePath = pending.specularTexturePath;
        material.embeddedNormalTexture = EmbeddedTextureData{};
        material.embeddedSpecularTexture = EmbeddedTextureData{};
    }
    const bool hasRootNodeTransform = std::any_of(
        parsed.pendingNodeTransforms.begin(),
        parsed.pendingNodeTransforms.end(),
        [this](const SceneSettings::PendingNodeTransform& transform) {
            return transform.nodeId == session_.document_.mesh.hierarchy.nodeId;
        }
    );
    if (parsed.hasLegacyTransformSettings && !hasRootNodeTransform) {
        ModelNode& rootNode = session_.document_.mesh.hierarchy;
        rootNode.transformTranslation = parsed.legacyTranslation;
        rootNode.transformRotationDegrees = parsed.legacyRotationDegrees;
        rootNode.transformScaleFactor = std::clamp(
            parsed.legacyScaleFactor,
            kMinimumModelScaleFactor,
            kMaximumModelScaleFactor
        );
    }
    for (const SceneSettings::PendingNodeTransform& transform : parsed.pendingNodeTransforms) {
        ModelNode* node = findSceneNodeById(session_.document_.mesh, transform.nodeId);
        if (node == nullptr) {
            continue;
        }
        node->transformTranslation = transform.translation;
        node->transformRotationDegrees = transform.rotationDegrees;
        node->transformScaleFactor = std::clamp(
            transform.scaleFactor,
            kMinimumModelScaleFactor,
            node->objectType == SceneObjectType::RealtimeEffect ? kMaximumRealtimeEffectScale : kMaximumModelScaleFactor
        );
    }
    for (const SceneSettings::PendingNodeRender& render : parsed.pendingNodeRenderSettings) {
        ModelNode* node = findSceneNodeById(session_.document_.mesh, render.nodeId);
        if (node == nullptr) {
            continue;
        }
        node->renderEnabled = render.enabled;
    }
    for (const SceneSettings::PendingNodeAnimation& animation : parsed.pendingNodeAnimations) {
        ModelNode* node = findSceneNodeById(session_.document_.mesh, animation.nodeId);
        if (node == nullptr) {
            continue;
        }
        node->rotationAnimationEnabled = animation.enabled;
        node->rotationAnimationInitialDegrees = animation.initialDegrees;
        node->rotationAnimationSpeedDegrees = animation.speedDegrees;
    }
    for (const SceneSettings::PendingNodeMaterial& material : parsed.pendingNodeMaterials) {
        ModelNode* node = findSceneNodeById(session_.document_.mesh, material.nodeId);
        if (node == nullptr) {
            continue;
        }
        if (material.materialIndex >= 0 &&
            static_cast<std::size_t>(material.materialIndex) >=
                std::min(firstUnmappedMaterial, session_.document_.mesh.materials.size())) {
            continue;
        }
        node->materialOverride = material.materialIndex;
    }

    // Migrate the previous node-owned shader/water settings into a material
    // so existing projects keep their appearance after shader ownership moves
    // from ModelNode to MaterialData.
    std::unordered_set<std::uint32_t> legacyNodeIds;
    for (const SceneSettings::PendingNodeShaders& shaders : parsed.pendingNodeShaders) {
        legacyNodeIds.insert(shaders.nodeId);
    }
    for (const SceneSettings::PendingNodeWater& water : parsed.pendingNodeWater) {
        legacyNodeIds.insert(water.nodeId);
    }
    for (const std::uint32_t nodeId : legacyNodeIds) {
        ModelNode* node = findSceneNodeById(session_.document_.mesh, nodeId);
        if (node == nullptr) {
            continue;
        }
        const auto shaderIt = std::find_if(
            parsed.pendingNodeShaders.begin(),
            parsed.pendingNodeShaders.end(),
            [nodeId](const SceneSettings::PendingNodeShaders& shaders) {
                return shaders.nodeId == nodeId;
            }
        );
        const auto waterIt = std::find_if(
            parsed.pendingNodeWater.begin(),
            parsed.pendingNodeWater.end(),
            [nodeId](const SceneSettings::PendingNodeWater& water) {
                return water.nodeId == nodeId;
            }
        );

        std::int32_t materialIndex = node->materialOverride;
        if (materialIndex < 0 ||
            static_cast<std::size_t>(materialIndex) >= session_.document_.mesh.materials.size()) {
            const bool hasSourcePart = !node->meshPartIndices.empty() &&
                node->meshPartIndices.front() < session_.document_.mesh.parts.size();
            const std::uint32_t sourceMaterialIndex = hasSourcePart
                ? session_.document_.mesh.parts[node->meshPartIndices.front()].materialIndex
                : 0;
            MaterialData migratedMaterial = sourceMaterialIndex < session_.document_.mesh.materials.size()
                ? session_.document_.mesh.materials[sourceMaterialIndex]
                : MaterialData{};
            migratedMaterial.name = "MigratedMaterial_" + std::to_string(nodeId);
            migratedMaterial.userCreated = true;
            migratedMaterial.userModified = false;
            session_.document_.mesh.materials.push_back(std::move(migratedMaterial));
            materialIndex = static_cast<std::int32_t>(session_.document_.mesh.materials.size() - 1);
            node->materialOverride = materialIndex;
        }

        MaterialData& material = session_.document_.mesh.materials[materialIndex];
        if (shaderIt != parsed.pendingNodeShaders.end() && material.shaderConfiguration.empty()) {
            material.shaderConfiguration = shaderIt->configuration;
        }
        if (waterIt != parsed.pendingNodeWater.end()) {
            material.waterShaderSettings = waterIt->settings;
        }
    }
}

SceneSnapshot Renderer::sceneSnapshot(const std::filesystem::path& target) const {
    SceneSnapshot snapshot{session_.document_};
    auto& resources = snapshot.resources;
    resources.sceneHasSkybox = skyboxEnabled_;
    const auto skybox = skyboxTexturePath_.generic_u8string();
    resources.skyboxImage.assign(skybox.begin(), skybox.end());
    resources.sceneHasSun = sunPresent_;
    resources.terrainPath = terrainResourcePath_;
    resources.waterPath = waterResourcePath_;
    resources.playerModelPath = playerModelResourcePath_;
    resources.mushroomModelPath = mushroomModelResourcePath_;
    resources.playerSpawnPosition = playerSpawnPosition_;
    resources.sceneHasPlayer = playerController_.active();
    resources.sceneClickToMove = playerClickToMove_;
    resources.playerMoveSpeedMultiplier = playerController_.moveSpeedMultiplier();
    resources.playerCameraFollowDistance = playerController_.cameraFollowDistance();
    resources.playerCameraHeight = playerController_.configuredCameraHeight();
    resources.forestPatch = forestPatch_;
    resources.forestSpecies = forestSpecies_;
    resources.savedPatrols = session_.document_.patrols;
    for (const auto& entry : session_.simulation_.gravity) resources.gravityNodeIds.push_back(entry.first);
    for (const auto& batch : session_.placementBatches_) snapshot.placements.push_back(batch.layout);
    if (terrainScene_) {
        snapshot.hasTerrain = true;
        snapshot.hasRoadMesh = terrainScene_->hasRoadLayout();
        resources.terrainDetails = terrainDetailsEnabled_;
        resources.terrainMeadowShading = terrainMeadowShading_;
        resources.grassHeightScale = grassHeightScale_;
        resources.grassGrowth = grassGrowth_;
        resources.savedOchreDirtRatio = ochreDirtRatio_;
        resources.savedRoadPaint = session_.roadPaint_;
        resources.roadLayoutPath = roadLayoutPath_;
        const auto& paths = terrainScene_->roadPaths();
        resources.savedRoadPaths.assign(paths.begin(), paths.begin() + std::min(paths.size(), inlineRoadPathCount_));
    }

    auto& parsed = snapshot.settings;
    parsed.cameraPosition = cameraPosition_;
    parsed.ambientLightColor = ambientLightColor_;
    parsed.ambientLightIntensity = ambientLightIntensity_;
    parsed.sunLightDirection = sunLightDirection_;
    parsed.sunLightColor = sunLightColor_;
    parsed.sunLightIntensity = sunLightIntensity_;
    parsed.postProcessEffect = postProcessEffect_;
    parsed.postProcessStrength = postProcessStrength_;
    parsed.postProcessParameter = postProcessParameter_;
    parsed.postProcessSplitPosition = postProcessSplitPosition_;
    parsed.postProcessSplitView = postProcessSplitView_;
    parsed.hdr = hdrSettings_;
    parsed.fog = distanceFogSettings_;
    parsed.authored = authoredView_;
    parsed.transition = transitionSettings_;
    const auto& view = authoredView_;
    const bool saveEffectFraming = effectCamera_ && !playerController_.active() && !transitionSettings_.enabled;
    const bool saveInitialCamera = !saveEffectFraming && (transitionSettings_.enabled || view.orbitEnabled);
    glm::vec3 savedCamera = saveInitialCamera ? transitionCameraStart_ : cameraPosition_;
    glm::vec3 savedTarget = cameraTarget_;
    if (!saveEffectFraming && !saveInitialCamera && previousSceneCamera_) {
        savedCamera = previousSceneCamera_->position;
    }
#ifdef VULKCORE_DESKTOP_EDITOR
    if (!saveInitialCamera && editor_.terrainEditorCamera_) {
        savedCamera = editor_.terrainEditorCamera_->originalPosition;
        savedTarget = editor_.terrainEditorCamera_->originalTarget;
    }
#endif
    parsed.cameraPosition = savedCamera;
    if (saveEffectFraming) {
        parsed.effectCamera = effectCamera_;
        parsed.effectCameraTarget = savedTarget;
    }
    for (const ModelNode& node : session_.document_.mesh.additionalNodes) {
        if (node.objectType != SceneObjectType::ParticleSystem) {
            continue;
        }
        const auto systemIt = particleSystems_.find(node.nodeId);
        if (systemIt != particleSystems_.end()) {
            parsed.pendingParticleSystems.push_back({node.nodeId, systemIt->second.settings()});
        }
    }
    collectRealtimeEffects(parsed, target);

    std::unordered_set<std::size_t> activeMaterialIndices;
    if (!session_.document_.mesh.materials.empty()) {
        activeMaterialIndices.insert(0);
    }
    for (const SceneModelResource& model : session_.document_.models) {
        for (std::size_t materialIndex = 0;
             materialIndex < model.materialCount;
             ++materialIndex) {
            const std::size_t sceneMaterialIndex =
                static_cast<std::size_t>(model.materialStart) + materialIndex;
            if (sceneMaterialIndex < session_.document_.mesh.materials.size()) {
                activeMaterialIndices.insert(sceneMaterialIndex);
            }
        }
    }
    for (const MeshPart& part : session_.document_.mesh.parts) {
        // Generated surfaces are present before node removals are loaded.
        // Preserve their material slots for saved overrides.
        const bool regenerated = part.nodeId == kTerrainRoadSceneNodeId ||
            (part.nodeId >= kWaterSceneNodeId && part.nodeId < kGrassSceneNodeId) ||
            grassLodForLayer(part.nodeId - kGrassLodNodeBase).has_value();
        if (part.materialIndex < session_.document_.mesh.materials.size() &&
            (regenerated || !session_.document_.removed.contains(part.nodeId))) {
            activeMaterialIndices.insert(part.materialIndex);
        }
    }
    if (sunPresent_ && sunMaterialIndex_ < session_.document_.mesh.materials.size()) {
        activeMaterialIndices.insert(sunMaterialIndex_);
    }
    const auto collectActiveNodeMaterials =
        [this, &activeMaterialIndices](const auto& self, const ModelNode& node) -> void {
            if (session_.document_.removed.contains(node.nodeId)) {
                return;
            }
            if (node.materialOverride >= 0 &&
                static_cast<std::size_t>(node.materialOverride) < session_.document_.mesh.materials.size()) {
                activeMaterialIndices.insert(
                    static_cast<std::size_t>(node.materialOverride)
                );
            }
            for (const ModelNode& child : node.children) {
                self(self, child);
            }
        };
    collectActiveNodeMaterials(collectActiveNodeMaterials, session_.document_.mesh.hierarchy);
    for (const ModelNode& node : session_.document_.mesh.additionalNodes) {
        collectActiveNodeMaterials(collectActiveNodeMaterials, node);
    }
    auto& materialIndexRemap = snapshot.materialIndices;
    const auto addMaterial = [&](std::size_t index) {
        if (activeMaterialIndices.contains(index)) materialIndexRemap.try_emplace(index, materialIndexRemap.size());
    };
    addMaterial(0);
    // The loader creates regular model materials before terrain and player materials,
    // including models added after those objects were created in the editor.
    for (const auto& model : session_.document_.models) {
        if (model.playerModel) continue;
        for (std::size_t index = 0; index < model.materialCount; ++index) {
            addMaterial(model.materialStart + index);
        }
    }
    for (std::size_t index = 1; index < session_.document_.mesh.materials.size(); ++index) {
        addMaterial(index);
    }
    return snapshot;
}

bool Renderer::removeSceneNodeById(std::uint32_t nodeId, bool authored) {
    const bool removingSun = sunPresent_ && nodeId == sunNodeId_;
    if (!authored && session_.document_.mesh.hierarchy.nodeId == nodeId && session_.document_.mesh.hierarchy.name == "Scene") {
        clearSceneData();
        updateBoundingBoxVertices();
        return true;
    }
    const auto removedNodeIds = session_.removeSubtree(session_.document_.reference(nodeId), authored);
    if (removedNodeIds.empty()) return false;
    editor_.clearSelection();

    const bool removingPlayer = std::find(removedNodeIds.begin(), removedNodeIds.end(),
        kPlayerSceneNodeId) != removedNodeIds.end();
    if (removingPlayer) {
        if (physicsWorld_) physicsWorld_->removePlayer();
        playerController_.clear();
#ifndef VULKCORE_OHOS
        playerAudio_.reset();
        basicAttackPressed_ = false;
#endif
        for (const auto& skill : playerSkillEffects_) {
            if (skill) stopRealtimeEffect(skill->nodeId);
        }
    }

    bool hasParticleResources = false;
    bool removesRealtimeEffect = false;
    for (const std::uint32_t removedNodeId : removedNodeIds) {
        removesRealtimeEffect |= realtimeEffects_.contains(removedNodeId);
        hasParticleResources = hasParticleResources ||
            particleSystems_.contains(removedNodeId) ||
            gpu_.uploads.particleTextures_.contains(removedNodeId) ||
            gpu_.particleDescriptorSets_.contains(removedNodeId);
    }
    if ((hasParticleResources || removesRealtimeEffect) && gpu_.frames.context_ != nullptr) {
        gpu_.frames.context_->waitIdle();
    }

    for (const std::uint32_t removedNodeId : removedNodeIds) {
        if (physicsWorld_) {
            physicsWorld_->removeGravityBox(removedNodeId);
            physicsWorld_->removeCharacterCapsule(removedNodeId);
        }
        particleSystems_.erase(removedNodeId);
        realtimeEffects_.erase(removedNodeId);
        for (auto& skill : playerSkillEffects_) {
            if (skill && skill->nodeId == removedNodeId) skill.reset();
        }
        gpu_.releaseParticle(removedNodeId);
    }
    if (removesRealtimeEffect && gpu_.targets.hdrComposition_ &&
        ((gpu_.targets.hdrComposition_->effectPostPass() && !hasRealtimePostEffects()) ||
         (gpu_.targets.hdrComposition_->hasBloom() && !realtimeHdrSettings(true).bloomLevels))) {
        configureHdrComposition();
    }
    if (std::find(
            removedNodeIds.begin(),
            removedNodeIds.end(),
            particleTexturePathNodeId_
        ) != removedNodeIds.end()) {
        particleTexturePathNodeId_ = std::numeric_limits<std::uint32_t>::max();
        particleTexturePathBuffer_.fill('\0');
    }

    recalculateSceneBounds();
    if (removingSun) {
        removeSunMesh();
        rebuildSceneGeometryResources();
    }
    updateBoundingBoxVertices();
    return true;
}



} // namespace VulkCore
