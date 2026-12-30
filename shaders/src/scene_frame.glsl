#ifndef VULKCORE_SCENE_FRAME_GLSL
#define VULKCORE_SCENE_FRAME_GLSL

#ifndef VULKCORE_SCENE_FRAME_BINDING
#define VULKCORE_SCENE_FRAME_BINDING 0
#endif

// 与 CPU 的 UniformBuffer.hpp 保持相同的 std140 布局。
layout(set = 0, binding = VULKCORE_SCENE_FRAME_BINDING) uniform UniformBufferObject {
    mat4 model;
    mat4 view;
    mat4 projection;
    vec4 time;
    vec4 viewport;
    vec4 ambientLight;
    vec4 sunLightDirection;
    vec4 sunLightColor;
    vec4 cameraPosition;
    vec4 playerPosition;
    vec4 playerVelocity;
    vec4 distanceFogParams;
    vec4 distanceFogHorizon;
    vec4 distanceFogUpper;
    vec4 daylight; // x 启用天空散射，y 云的时间（秒），z 启用云纹理，w 启用天空贴图。
    vec4 floatingMist; // x 数量，y 全局浓度，z 时间，w 保留。
    vec4 mistCenters[16]; // xyz 椭球中心，w 单团密度。
    vec4 mistInverseRadii[16]; // xyz 三轴半径的倒数，w 噪声种子。
    vec4 environmentFogRanges; // 起止距离、低处雾底部高度、顶部高度，结束距离为零时禁用。
    vec4 environmentFogColor; // 线性 RGB，距离雾最大权重。
    vec4 environmentFogHeightColor; // 线性 RGB，高度雾最大权重。
    vec4 terrainStyle; // x 为 1 时是循环草原，-1 为手绘分块地形，0 为原材质。分块地形的 y 为草高倍率。
    vec4 meadowCrowns[8];
    vec4 driftSurface[21]; // XZ origin, inverse spacing, then 9x9 heights
    mat4 sunShadowMatrices[3];
    vec4 sunShadowParams; // xy 视空间分界，z 单级分辨率，w 启用标记。
    vec4 sunShadowBias;
    vec4 grassBladeWidthRange; // xy 草叶底边宽度的最小值和最大值，采用地形单位。
    vec4 effectLightCount;
    vec4 effectLightPosition[8];
    vec4 effectLightColor[8];
} ubo;

// The renderer can specialize the tiled meadow terrain and its two blade
// LODs. All other draws retain the per-frame style selection.
#ifdef VULKCORE_PAINTED_SPECIALIZATION
layout(constant_id = 1) const bool paintedVariant = false;
#else
const bool paintedVariant = false;
#endif
bool paintedTerrain() { return paintedVariant || ubo.terrainStyle.x < -0.5; }
bool meadowLightingEnabled() { return paintedVariant || abs(ubo.terrainStyle.x) > 0.5; }

// 撤销场景归一化中的平移和统一缩放，供世界空间的云和雾使用。
vec3 daylightWorldPosition(vec3 scenePosition) {
    return (scenePosition - ubo.model[3].xyz) / max(ubo.cameraPosition.w, 1e-8);
}

#endif
