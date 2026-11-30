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
    vec4 daylight; // x 启用晴天散射，y 云的时间（秒），z 启用云纹理，w 保留。
    vec4 floatingMist; // x 数量，y 全局浓度，z 时间，w 保留。
    vec4 mistCenters[16]; // xyz 椭球中心，w 单团密度。
    vec4 mistInverseRadii[16]; // xyz 三轴半径的倒数，w 噪声种子。
    vec4 reservedCloudPuffs[33]; // 保留旧版云团占用的位置，使后续字段偏移不变。
    mat4 sunShadowMatrices[3];
    vec4 sunShadowParams; // xy 视空间分界，z 单级分辨率，w 启用标记。
    vec4 sunShadowBias;
    vec4 grassBladeWidthRange; // xy 草叶底边宽度的最小值和最大值，采用地形单位。
    vec4 effectLightCount;
    vec4 effectLightPosition[8];
    vec4 effectLightColor[8];
} ubo;

// 撤销场景归一化中的平移和统一缩放，供世界空间的云和雾使用。
vec3 daylightWorldPosition(vec3 scenePosition) {
    return (scenePosition - ubo.model[3].xyz) / max(ubo.cameraPosition.w, 1e-8);
}

#endif
