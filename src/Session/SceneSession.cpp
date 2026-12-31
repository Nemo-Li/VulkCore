#include "vulkcore/Session/SceneSession.hpp"

#include "../Scene/ColliderYaml.hpp"
#include <cctype>
#include <utility>

namespace VulkCore {

void SceneSession::replaceMesh(MeshData mesh) {
    document_.replaceMesh(std::move(mesh));
    simulation_ = {};
    placementBatches_.clear();
    roadPaint_.clear();
    request(SceneChange::None);
    ++revision_;
    markSaved();
}

const SkeletalAnimationInstance* SceneSession::animation(std::uint32_t id, bool viewer) const {
    for (const auto& instance : document_.mesh.skeletalAnimationInstances) {
        if ((viewer ? instance.rootNodeId : instance.ownerNodeId) == id && instance.animationCount) return &instance;
    }
    return nullptr;
}

bool SceneSession::editAnimation(std::uint32_t id, bool viewer,
    const std::function<bool(SkeletalAnimationInstance&)>& edit) {
    const auto* found = animation(id, viewer);
    if (!found) return false;
    auto& instances = document_.mesh.skeletalAnimationInstances;
    auto& instance = instances[found - instances.data()];
    if (!edit(instance)) return false;
    if (!viewer) instance.settingsEdited = true;
    return true;
}

bool SceneSession::showViewerModel(std::size_t index, std::optional<std::size_t> shape) {
    auto& models = document_.mesh.hierarchy.children;
    if (index >= models.size()) return false;
    auto& children = models[index].children;
    if (shape && *shape >= children.size()) return false;
    for (std::size_t i = 0; i < models.size(); ++i) models[i].renderEnabled = i == index;
    for (std::size_t i = 0; i < children.size(); ++i) {
        children[i].renderEnabled = children[i].meshPartIndices.empty() || !shape || i == *shape;
    }
    return true;
}

void SceneSession::request(SceneChange action, std::filesystem::path path) {
    pending_ = {action, std::move(path)};
    confirmed_ = false;
}

std::optional<SceneRequest> SceneSession::takeRequest() {
    if (pending() == SceneChange::None || needsConfirmation()) return std::nullopt;
    confirmed_ = false;
    return std::exchange(pending_, {});
}

bool SceneSession::editNode(NodeRef ref, const std::function<bool(ModelNode&)>& edit) {
    auto* target = document_.resolve(ref);
    if (!target || !edit(*target)) return false;
    changed();
    return true;
}

bool SceneSession::editMaterial(std::size_t index, const std::function<bool(MaterialData&)>& edit) {
    auto& materials = document_.mesh.materials;
    if (index >= materials.size() || !edit(materials[index])) return false;
    changed();
    return true;
}

bool SceneSession::equip(NodeRef owner, std::string_view bone, std::uint32_t model) {
    if (!node(owner) || (model && !node(model))) return false;
    const auto matches = [&](const BoneAttachment& a) {
        return a.owner == owner.nodeId && a.bone == bone;
    };
    if (!std::any_of(document_.attachments.begin(), document_.attachments.end(),
        [&](const auto& a) { return matches(a) && (!model || a.model == model); })) return false;
    bool modified = false;
    for (auto& a : document_.attachments) {
        if (!matches(a)) continue;
        modified |= a.equipped != (a.model == model);
        a.equipped = a.model == model;
    }
    changed(modified);
    return true;
}

bool SceneSession::setPatrol(NodeRef ref, EnemyPatrol patrol) {
    if (!node(ref)) return false;
    document_.patrols.insert_or_assign(ref.nodeId, std::move(patrol));
    changed();
    return true;
}

ImportDefaults readImportDefaults(const std::filesystem::path& file, const std::filesystem::path& model) {
    if (!std::filesystem::exists(file)) return {};
    auto name = model.filename().u8string();
    std::transform(name.begin(), name.end(), name.begin(),
        [](unsigned char c) { return static_cast<char8_t>(std::tolower(c)); });
    const auto settings = collider_yaml::load(file);
    const auto item = settings[std::string(name.begin(), name.end())];
    if (!item) return {};
    return {collider_yaml::parse(item), item["group"].as<std::string>(""), item["idle"].as<std::string>("")};
}

ColliderConfig SceneSession::collider(std::uint32_t id) const {
    if (const auto it = document_.characterCapsules.find(id); it != document_.characterCapsules.end())
        return {ColliderType::Character, it->second};
    if (const auto it = document_.staticColliders.find(id); it != document_.staticColliders.end())
        return {it->second};
    return {usesGravity(id) ? ColliderType::GravityBox : ColliderType::None};
}

bool SceneSession::setCollider(NodeRef ref, ColliderConfig config) {
    const auto* root = node(ref);
    if (!root || !root->hasBounds) return false;
    const auto id = ref.nodeId;
    const auto current = collider(id);
    if (config.type == ColliderType::Character) {
        const auto [h, r] = config.capsule;
        if (!std::isfinite(h) || !std::isfinite(r) || r <= 0 || h < 2 * r) return false;
        if (current.type == config.type && current.capsule.height == h && current.capsule.radius == r) return false;
    } else if (current.type == config.type) return false;
    if (current.type != ColliderType::None) {
        const auto reset = [&](auto& self, const ModelNode& part) -> void {
            simulation_.colliderResets.push_back(part.nodeId);
            for (const auto& child : part.children) self(self, child);
        };
        reset(reset, *root);
    }
    document_.characterCapsules.erase(id);
    document_.staticColliders.erase(id);
    simulation_.gravity.erase(id);
    if (config.type == ColliderType::GravityBox) simulation_.gravity.try_emplace(id);
    else if (config.type == ColliderType::Character) document_.characterCapsules.emplace(id, config.capsule);
    else if (config.type != ColliderType::None) document_.staticColliders.emplace(id, config.type);
    changed();
    return true;
}

bool SceneSession::placeImportedNode(NodeRef ref, const std::filesystem::path& path, const DropContext& input) {
    auto* node = document_.resolve(ref);
    if (!node) return false;
    if (node->hasBounds) {
        const auto bytes = path.stem().u8string();
        std::string assetName(bytes.begin(), bytes.end());
        std::transform(assetName.begin(), assetName.end(), assetName.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (assetName.starts_with("enemy_")) {
            auto [entry, inserted] = document_.patrols.try_emplace(node->nodeId);
            if (inserted && !input.defaults.idleClip.empty()) {
                entry->second.offset = glm::vec2(0);
                entry->second.idleClip = input.defaults.idleClip;
            }
        }
        if (!input.defaults.modelGroup.empty()) {
            const auto group = std::find_if(node->children.begin(), node->children.end(), [&](const ModelNode& child) {
                return child.name == input.defaults.modelGroup && child.hasBounds;
            });
            if (group != node->children.end()) {
                for (auto& child : node->children) child.renderEnabled = &child == &*group;
                node->boundsMinimum = group->boundsMinimum;
                node->boundsMaximum = group->boundsMaximum;
            }
        }
        setCollider(ref, input.defaults.collider);
        const bool grounded = !usesGravity(node->nodeId);
        if (input.height) {
            const glm::mat4 parentTransform = nodeManualTransform(document_.mesh.hierarchy,
                document_.mesh.hierarchy, input.modelCenter, input.modelScale);
            const glm::vec3 halfSize = (node->boundsMaximum - node->boundsMinimum) * 0.5f;
            const glm::vec3 halfExtents = glm::abs(glm::vec3(parentTransform[0])) * halfSize.x +
                glm::abs(glm::vec3(parentTransform[1])) * halfSize.y +
                glm::abs(glm::vec3(parentTransform[2])) * halfSize.z;
            glm::vec3 dropPoint = input.target;
            if (input.player && glm::length(input.viewDirection) > 0.00001f) {
                // Leave room for both the model and the player's capsule.
                const float clearance = 2.0f + glm::length(glm::vec2(halfExtents.x, halfExtents.z));
                const glm::vec2 ahead = glm::normalize(input.viewDirection) * clearance;
                dropPoint.x = input.player->x + ahead.x;
                dropPoint.z = input.player->z + ahead.y;
            }
            if (const auto height = input.height({dropPoint.x, dropPoint.z})) {
                dropPoint.y = grounded ? *height : std::max(dropPoint.y, *height + 0.75f);
            } else {
                dropPoint = input.terrainCenter;
                if (!grounded) dropPoint.y += 0.75f;
            }

            const glm::vec3 modelCenter(parentTransform *
                glm::vec4((node->boundsMinimum + node->boundsMaximum) * 0.5f, 1.0f));
            const glm::vec3 modelBase = modelCenter - glm::vec3(0.0f, halfExtents.y, 0.0f);
            translateSceneNode(*node, parentTransform, (dropPoint - modelBase) * input.modelScale);
        }
    }
    changed();
    return true;
}

namespace {
void collectModelNodeIds(const ModelNode& node, std::vector<std::uint32_t>& nodeIds) {
    nodeIds.push_back(node.nodeId);
    for (const ModelNode& child : node.children) {
        collectModelNodeIds(child, nodeIds);
    }
}

bool removeModelNodeFromChildren(
    ModelNode& parent,
    std::uint32_t nodeId,
    std::vector<std::uint32_t>& removedNodeIds
) {
    const auto childIt = std::find_if(
        parent.children.begin(),
        parent.children.end(),
        [nodeId](const ModelNode& child) {
            return child.nodeId == nodeId;
        }
    );
    if (childIt != parent.children.end()) {
        collectModelNodeIds(*childIt, removedNodeIds);
        parent.children.erase(childIt);
        return true;
    }

    for (ModelNode& child : parent.children) {
        if (removeModelNodeFromChildren(child, nodeId, removedNodeIds)) {
            return true;
        }
    }
    return false;
}
} // namespace

std::vector<std::uint32_t> SceneSession::removeSubtree(NodeRef ref, bool authored) {
    const auto nodeId = ref.nodeId;
    if (ref != document_.reference(nodeId)) return {};
    if (authored && (!node(ref) || nodeId == document_.mesh.hierarchy.nodeId ||
        (nodeId >= kTerrainSceneNodeId && nodeId < kPlayerSceneNodeId) || nodeId == kTerrainRoadSceneNodeId)) return {};
    std::vector<std::uint32_t> removedNodeIds;
    bool removed = false;
    if (document_.mesh.hierarchy.nodeId == nodeId) {
        collectModelNodeIds(document_.mesh.hierarchy, removedNodeIds);
        ModelNode replacement;
        replacement.nodeId = nodeId;
        replacement.renderEnabled = false;
        document_.mesh.hierarchy = std::move(replacement);
        removed = true;
    } else if (removeModelNodeFromChildren(document_.mesh.hierarchy, nodeId, removedNodeIds)) {
        removed = true;
    } else {
        const auto nodeIt = std::find_if(
            document_.mesh.additionalNodes.begin(),
            document_.mesh.additionalNodes.end(),
            [nodeId](const ModelNode& node) {
                return node.nodeId == nodeId;
            }
        );
        if (nodeIt != document_.mesh.additionalNodes.end()) {
            collectModelNodeIds(*nodeIt, removedNodeIds);
            document_.mesh.additionalNodes.erase(nodeIt);
            removed = true;
        } else {
            for (auto& object : document_.mesh.additionalNodes) {
                if (removeModelNodeFromChildren(object, nodeId, removedNodeIds)) {
                    removed = true;
                    break;
                }
            }
        }
    }
    if (!removed) {
        return {};
    }
    // Equipment models are separate scene roots owned by the deleted character.
    for (const auto& a : document_.attachments) {
        if (std::find(removedNodeIds.begin(), removedNodeIds.end(), a.owner) != removedNodeIds.end()) {
            removeModelNodeFromChildren(document_.mesh.hierarchy, a.model, removedNodeIds);
        }
    }
    for (const auto id : removedNodeIds) {
        document_.invalidate(id);
        document_.removed.insert(id);
        document_.patrols.erase(id);
        document_.characterCapsules.erase(id);
        document_.staticColliders.erase(id);
        simulation_.patrolStates.erase(id);
        simulation_.gravity.erase(id);
        simulation_.transforms.erase(id);
        simulation_.visibility.erase(id);
    }
    const auto removedId = [&](std::uint32_t id) { return document_.removed.contains(id); };
    std::erase_if(document_.mesh.skeletalAnimationInstances, [&](const auto& instance) {
        return removedId(instance.rootNodeId) || removedId(instance.ownerNodeId);
    });
    std::erase_if(document_.attachments, [&](const auto& a) { return removedId(a.model) || removedId(a.owner); });
    std::erase_if(document_.models, [&](const auto& model) { return removedId(model.rootNodeId); });
    changed(authored);
    return removedNodeIds;
}

bool SceneSession::paintRoad(RoadSurface surface, float radius, glm::vec2 point, bool continuing) {
    if (!roadPaint_.paint(surface, radius, point, continuing)) return false;
    changed();
    return true;
}

bool SceneSession::addPlacement(PlacementBatch layout, std::size_t model) {
    if (placementBatches_.size() >= kMaxPlacementBatches) return false;
    placementBatches_.push_back({std::move(layout), model});
    changed();
    return true;
}

bool SceneSession::replacePlacement(std::size_t index, PlacementBatch layout) {
    if (index >= placementBatches_.size() || layout.instances.empty()) return false;
    placementBatches_[index].layout = std::move(layout);
    changed();
    return true;
}

bool SceneSession::moveInstance(std::size_t batch, std::size_t instance, glm::vec3 position) {
    if (batch >= placementBatches_.size()) return false;
    auto& layout = placementBatches_[batch].layout;
    if (instance >= layout.instances.size()) return false;
    layout.instances[instance].position = position;
    if (layout.count == 1) layout.center = {position.x, position.z};
    changed();
    return true;
}

bool SceneSession::removePlacement(std::size_t index) {
    if (index >= placementBatches_.size()) return false;
    placementBatches_.erase(placementBatches_.begin() + index);
    changed();
    return true;
}

} // namespace VulkCore
