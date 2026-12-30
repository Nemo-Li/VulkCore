#include "vulkcore/Renderer/Renderer.hpp"
#include "RendererPrivate.hpp"
#include "vulkcore/Utils/ModelLoader.hpp"
#include <glm/gtc/matrix_transform.hpp>

#include "vulkcore/Terrain/Terrain.hpp"

namespace VulkCore {
using namespace renderer_detail;

void Renderer::updateSunShadowUniforms(UniformBufferObject& frame) {
    gpu_.targets.sunShadowsActive_ = gpu_.targets.sunShadowRenderPass_ && frame.sunLightDirection.w > 0.0f;
    if (!gpu_.targets.sunShadowsActive_) return;

    const glm::vec3 sun = glm::normalize(glm::vec3(frame.sunLightDirection));
    const glm::vec3 up = std::abs(sun.y) > 0.95f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::mat4 lightView = glm::lookAt(glm::vec3(0.0f), -sun, up);
    glm::vec3 minimum(std::numeric_limits<float>::max());
    glm::vec3 maximum(std::numeric_limits<float>::lowest());
    const auto includePoint = [&](glm::vec3 point) {
        minimum = glm::min(minimum, point);
        maximum = glm::max(maximum, point);
    };
    const auto includeBox = [&](const glm::mat4& transform, glm::vec3 lo, glm::vec3 hi) {
        for (unsigned corner = 0; corner < 8; ++corner) {
            const glm::vec3 p(corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y, corner & 4 ? hi.z : lo.z);
            includePoint(glm::vec3(transform * glm::vec4(p, 1.0f)));
        }
    };
    const auto includeNode = [&](const auto& self, const ModelNode& node) -> void {
        if (!isSceneNodeRenderEnabled(node.nodeId) || node.nodeId == kSunSceneNodeId) return;
        if (node.hasBounds && !node.meshPartIndices.empty()) {
            includeBox(lightView * frame.model * transformForSceneNode(node.nodeId),
                node.boundsMinimum, node.boundsMaximum);
        }
        for (const ModelNode& child : node.children) self(self, child);
    };
    includeNode(includeNode, session_.document_.mesh.hierarchy);
    for (const ModelNode& root : session_.document_.mesh.additionalNodes) includeNode(includeNode, root);
    if (terrainScene_) {
        includeBox(lightView * frame.model, terrainScene_->boundsMinimum(), terrainScene_->boundsMaximum());
    }
    for (const ParticleVertex& vertex : particleVertices_) {
        includePoint(glm::vec3(lightView * glm::vec4(vertex.position, 1.0f)));
    }

    const float scale = std::max(frame.cameraPosition.w, 1e-8f);
    const float nearSplit = terrainScene_ ? 32.0f * scale : 5.0f;
    const float midSplit = terrainScene_ ? 256.0f * scale : 22.0f;
    frame.sunShadowParams = glm::vec4(nearSplit, midSplit, static_cast<float>(gpu_.targets.sunShadowTileSize_), 1.0f);
    const glm::mat4 lightFromView = lightView * glm::inverse(frame.view);
    const glm::mat4 viewFromClip = glm::inverse(frame.projection);
    const glm::vec3 lightCamera(lightFromView[3]);
    if (minimum.x > maximum.x) {
        minimum = lightCamera - glm::vec3(midSplit);
        maximum = lightCamera + glm::vec3(midSplit);
    }
    // Keep the light-axis range large enough for off-camera occluders, including terrain
    // peaks, while fitting each near slice tightly in the other two dimensions.
    const float zPad = std::max({0.05f * (maximum.z - minimum.z), 4.0f * scale, 0.01f * midSplit});
    const float zNear = -maximum.z - zPad;
    const float zFar = -minimum.z + zPad;
    const auto sliceProjection = [&](float start, float end, std::size_t cascade) {
        glm::vec2 center = glm::vec2(minimum + maximum) * 0.5f;
        float radius = std::max(std::max(maximum.x - minimum.x, maximum.y - minimum.y) * 0.5f, midSplit * 0.05f);
        if (cascade + 1 < kSunShadowCascadeCount) {
            const float middle = (start + end) * 0.5f;
            center = glm::vec2(lightFromView * glm::vec4(0, 0, -middle, 1));
            radius = 0.0f;
            for (const float distance : {start, end}) {
                for (const float x : {-1.0f, 1.0f}) {
                    for (const float y : {-1.0f, 1.0f}) {
                        const glm::vec3 p(viewFromClip * glm::vec4(x, y, 0, 1));
                        const glm::vec3 corner = p * (distance / -p.z);
                        radius = std::max(radius, glm::length(corner - glm::vec3(0, 0, -middle)));
                    }
                }
            }
        }
        radius *= 1.06f; // Leave room for PCF and cascade blending at the edges.
        const float texel = 2.0f * radius / gpu_.targets.sunShadowTileSize_;
        center = glm::round(center / texel) * texel; // Stabilize the map under camera translation.
        frame.sunShadowBias[static_cast<int>(cascade)] = std::max(0.22f * texel / (zFar - zNear), 0.000005f);
        return glm::orthoRH_ZO(center.x - radius, center.x + radius,
            center.y - radius, center.y + radius, zNear, zFar);
    };

    const std::array projections{sliceProjection(0.0f, nearSplit, 0),
        sliceProjection(nearSplit * 0.82f, midSplit, 1), sliceProjection(0.0f, 0.0f, 2)};
    for (std::size_t i = 0; i < kSunShadowCascadeCount; ++i) {
        frame.sunShadowMatrices[i] = projections[i] * lightView;
        gpu_.targets.sunShadowClipFromWorld_[i] = frame.sunShadowMatrices[i] * frame.model;
        gpu_.targets.shadowReceivers[i] = std::abs(frame.terrainStyle.x) > 0.5f
            ? ShadowReceiver(frame, i) : ShadowReceiver{};
        // Reuse material vertex stages with the light's projection. The actual camera
        // position stays intact for grass LOD and other view-dependent geometry.
        UniformBufferObject shadow = frame;
        shadow.view = lightView;
        shadow.projection = projections[i];
        shadow.sunShadowParams.w = 0.0f;
        gpu_.targets.shadowViews[i] = shadow;
    }
}

} // namespace VulkCore
