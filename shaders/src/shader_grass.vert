#version 450
#extension GL_GOOGLE_include_directive : require

// 草叶和花卡的实例化顶点阶段。从少量实例属性重建轮廓、风动和踩踏。

// 与 CPU GrassInstance 对应。xyz 分别保存根位置和地表法线。
// w 分别保存高度和宽度参数，草叶存随机种子，卡片存实际宽度。
// motion 为朝向角、倾斜随机值、风相位和形状变化。
layout(location = 0) in vec4 inRootHeight;
layout(location = 1) in vec4 inNormalWidth;
layout(location = 2) in vec4 inMotion;
layout(location = 3) in vec4 inMapColor;

#include "scene_frame.glsl"
#include "terrain_road_weights.glsl"
#include "meadow_shading.glsl"

layout(push_constant) uniform MaterialPushConstants {
    mat4 nodeTransform;
    vec4 baseColor;
    uint textureFlags;
    float ochreDirtRatio;
    float roughness;
    float opacity;
    vec4 waterFlow;
    vec4 waterSurface;
} material;

layout(location = 0) out vec2 fragBladeUv;
layout(location = 1) out vec3 fragNormal;
layout(location = 2) out vec3 fragWorldPosition;
layout(location = 3) flat out float fragLod;
layout(location = 4) flat out float fragVariation;
layout(location = 5) flat out vec4 fragMapColor;
layout(location = 6) flat out float fragCanopyBlend;
layout(location = 7) flat out float fragWindGust;
layout(location = 8) flat out float fragClumpTint;

layout(constant_id = 0) const bool legacyRoadBrush = true;

const float bladeRows[5] = float[](0.0, 0.28, 0.58, 0.82, 1.0);

vec2 growthNoiseAt(ivec2 cell) {
    uint seed = (uint(cell.x) * 0x9E3779B9u) ^ (uint(cell.y) * 0x85EBCA6Bu) ^ 0xB07F123u;
    seed = (seed ^ (seed >> 16u)) * 0x7FEB352Du;
    seed = (seed ^ (seed >> 15u)) * 0x846CA68Bu;
    seed ^= seed >> 16u;
    return vec2(uvec2(seed & 0xFFFFu, seed >> 16u)) * (2.0 / 65535.0) - 1.0;
}

vec2 growthNoise(vec2 position) {
    ivec2 cell = ivec2(floor(position));
    vec2 t = fract(position);
    t = t * t * (3.0 - 2.0 * t);
    vec2 lower = mix(growthNoiseAt(cell), growthNoiseAt(cell + ivec2(1, 0)), t.x);
    vec2 upper = mix(growthNoiseAt(cell + ivec2(0, 1)), growthNoiseAt(cell + ivec2(1, 1)), t.x);
    return mix(lower, upper, t.y);
}

float bladeDither(vec2 root) {
    return fract(sin(dot(root, vec2(12.9898, 78.233))) * 43758.5453);
}

// Deterministic Voronoi-style world-space grass clump center (cell ~1.6m) + per-clump hash.
vec3 nearestClump(vec2 worldXZ) {
    const float clumpSize = 1.6;
    vec2 baseCell = floor(worldXZ / clumpSize);
    float bestDist2 = 1e9;
    vec2 bestCenter = worldXZ;
    float bestHash = 0.5;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dx = -1; dx <= 1; ++dx) {
            vec2 cell = baseCell + vec2(float(dx), float(dz));
            float h1 = meadowHash21(cell + vec2(3.1, 7.7));
            float h2 = meadowHash21(cell + vec2(19.4, -5.3));
            vec2 center = (cell + vec2(0.18 + h1 * 0.64, 0.18 + h2 * 0.64)) * clumpSize;
            vec2 delta = worldXZ - center;
            float dist2 = dot(delta, delta);
            if (dist2 < bestDist2) {
                bestDist2 = dist2;
                bestCenter = center;
                bestHash = meadowHash21(cell + vec2(-11.2, 23.8));
            }
        }
    }
    return vec3(bestCenter.x, bestCenter.y, bestHash);
}

void main() {
    // waterSurface 分别保存高度倍率、最小和最大倾斜弧度、GrassLod。
    // LOD1 的 y、z 分别是最小草丛宽度和按镜头俯角计算的可见比例。
    float lod = material.waterSurface.w;
    bool nearBlade = lod < 0.5;
    bool billboard = lod > 0.5 && lod < 1.5;
    bool vegetation = nearBlade || billboard;
    bool terrainDetail = lod > 4.5;
    vec3 root = inRootHeight.xyz;
    mat4 model = ubo.model * material.nodeTransform;
    float sceneScale = max(abs(ubo.cameraPosition.w), 0.000001);
    vec3 rootScene = (model * vec4(root, 1.0)).xyz;
    vec3 cameraDelta = ubo.cameraPosition.xyz - rootScene;
    float distanceWorld = (vegetation ? length(cameraDelta) : length(cameraDelta.xz)) / sceneScale;
    vec4 fade = material.waterFlow;
    float fadeIn = billboard ? smoothstep(fade.x, fade.y, distanceWorld) : 1.0;
    float fadeOut = 1.0 - smoothstep(fade.z, fade.w, distanceWorld);
    float visibility = billboard ? fadeIn * material.waterSurface.z : fadeOut;
    float dither = bladeDither(root.xz);
    // Reject invisible instances before doing wind and growth work for each vertex.
    gl_Position = vec4(0.0, 0.0, -1.0, 1.0);
    fragWindGust = 0.0;
    fragClumpTint = 0.5;
    if (fadeOut <= 0.0 || visibility <= dither) return;

    vec3 rootNormal = inNormalWidth.xyz;
    vec3 right;
    vec3 forward;
    mat3 localFromScene = inverse(mat3(model));
    vec3 localViewRaw = localFromScene * cameraDelta;
    float localViewLen2 = dot(localViewRaw, localViewRaw);
    vec3 localView = localViewLen2 > 1e-10 ? localViewRaw * inversesqrt(localViewLen2) : vec3(0.0, 0.0, 1.0);
    if (billboard) {
        // Rotate the card around its growth axis using the direction from its root to the camera.
        vec3 widthDirection = cross(rootNormal, localView);
        float widthLengthSquared = dot(widthDirection, widthDirection);
        if (widthLengthSquared < 1e-6) return;
        right = widthDirection * inversesqrt(widthLengthSquared);
        forward = cross(right, rootNormal);
    } else {
        float yaw = inMotion.x;
        right = vec3(cos(yaw), 0.0, sin(yaw));
        forward = vec3(-right.z, 0.0, right.x);
    }
    // 近处草叶由四对边缘顶点和一个尖端构成，卡片只用两行。与 CPU 的 kGrassIndices 对应。
    bool tip = nearBlade && gl_VertexIndex == 8;
    float side = tip ? 0.0 : float(gl_VertexIndex & 1) * 2.0 - 1.0;
    int row = gl_VertexIndex / 2;
    float heightWeight = nearBlade ? bladeRows[row] : float(row);
    // 二次弯曲让草根保持固定、叶尖偏移更大。沿高度收窄并扭转宽度轴以塑造叶片轮廓。
    float bendWeight = heightWeight * heightWeight;
    bool groundDetail = terrainDetail && inMotion.y >= 2.0 && inMotion.y < 4.0;
    float sourceHeight = inRootHeight.w * (groundDetail ? 1.0 : material.waterSurface.x);
    float shortGrass = 0.0;
    if (legacyRoadBrush) {
        float dirtRatio = clamp(material.ochreDirtRatio, 0.0, 1.0);
        // Fade the brush's roadside height gradient as the painted dirt fades.
        float ochreVergeStrength = min(1.0, 2.0 * dirtRatio);
        vec3 roads = terrainRoadWeights(root.xz, vegetation, ochreVergeStrength, shortGrass);
        float ochreGrass = 1.0 - dirtRatio;
        if (vegetation && roads.x > 0.0 && dirtRatio > 0.0 && dirtRatio < 1.0) {
            float tuft = smoothstep(0.42, 0.82, roadGrassClusters(root.xz));
            ochreGrass += (tuft - 0.5) * (2.0 * min(dirtRatio, 1.0 - dirtRatio));
        }
        float roadVisibility = 1.0 - clamp(dot(roads, vec3(1.0 - ochreGrass, 1.0, 1.0)), 0.0, 1.0);
        if (visibility * roadVisibility <= dither) return;
    }
    // TerrainDetailShape values: upright, petal, ground, stone, stem.
    if (groundDetail) {
        vec3 tangent = normalize(right - rootNormal * dot(right, rootNormal));
        vec3 bitangent = cross(rootNormal, tangent);
        vec3 localPosition = root + rootNormal * 0.025 + tangent * (side * 0.5 * inNormalWidth.w) +
            bitangent * ((heightWeight - 0.5) * sourceHeight);
        fragWorldPosition = (model * vec4(localPosition, 1.0)).xyz;
        gl_Position = ubo.projection * ubo.view * vec4(fragWorldPosition, 1.0);
        fragBladeUv = vec2(side * 0.5 + 0.5, heightWeight);
        fragNormal = normalize(transpose(localFromScene) * rootNormal);
        fragLod = lod;
        fragVariation = inMotion.w;
        fragCanopyBlend = inMotion.y;
        fragWindGust = 0.0;
        fragClumpTint = 0.5;
        return;
    }
    float shortHeight = mix(0.085, 0.22, inMotion.y);
    float bladeHeight = mix(sourceHeight, min(sourceHeight, shortHeight), shortGrass);
    float width = inNormalWidth.w;
    if (nearBlade) {
        float baseWidth = mix(ubo.grassBladeWidthRange.x, ubo.grassBladeWidthRange.y, width);
        baseWidth = mix(baseWidth, min(baseWidth, mix(0.016, 0.030, width)), shortGrass);
        if (inMapColor.a > 0.0) baseWidth *= min(1.0, sourceHeight / 0.70);
        // Natural BOTW leaf silhouette: sturdy lower-mid body tapering gracefully to a crisp blade tip.
        float bladeProfile = mix(1.0, 0.12, pow(heightWeight, 1.42));
        width = baseWidth * bladeProfile;
        // Gently compensate distance thinning in the 30-40m LOD0 fade-out band.
        width *= 1.0 + (1.0 - fadeOut) * 0.45;
    }
    float canopyBlend = 0.0;
    if (billboard) {
        width *= mix(1.0, 0.36, shortGrass);
        // Use the uncollapsed canopy footprint so fading does not feed back into the test.
        vec4 rootView = ubo.view * vec4(rootScene, 1.0);
        float heightPixels = bladeHeight * sceneScale * abs(ubo.projection[1][1]) *
            (ubo.viewport.y * 0.5) / max(-rootView.z, 0.000001);
        float widthCoverage = smoothstep(material.waterSurface.y, 0.66, width);
        float screenCoverage = smoothstep(2.5, 6.0, heightPixels);
        float canopy = fadeOut * widthCoverage * screenCoverage;
        if (canopy <= 0.0) return;
        bladeHeight *= canopy;
        canopyBlend = 1.0 - canopy;
    }
    float twist = nearBlade ? (inMotion.w - 0.5) * 0.48 * heightWeight : 0.0;
    vec3 widthAxis = right * cos(twist) + forward * sin(twist);
    float tallBladeMask = smoothstep(0.14, 0.42, bladeHeight);
    if (nearBlade) {
        // Subtle edge-on stabilization without bloating slender blades into wide ribbons.
        vec2 viewXZ = normalize(localView.xz + vec2(1e-5, 0.0));
        vec2 axisXZ = normalize(widthAxis.xz + vec2(1e-5, 0.0));
        float edgeOn = abs(dot(axisXZ, viewXZ));
        width *= (1.0 + edgeOn * (0.14 + 0.16 * tallBladeMask));
        vec3 billRight = cross(rootNormal, localView);
        float billLen2 = dot(billRight, billRight);
        if (billLen2 > 1e-6) {
            billRight *= inversesqrt(billLen2);
            if (dot(billRight, widthAxis) < 0.0) billRight = -billRight;
            widthAxis = normalize(mix(widthAxis, billRight, edgeOn * 0.34));
        }
    }
    float clumpTint = 0.5;
    vec2 clumpRadialDir = vec2(0.0);
    float clumpRadialWeight = 0.0;
    if (vegetation) {
        vec3 clump = nearestClump(root.xz);
        clumpTint = clump.z;
        vec2 radial = root.xz - clump.xy;
        float radialLen = length(radial);
        if (radialLen > 1e-4) {
            clumpRadialDir = radial / radialLen;
            clumpRadialWeight = clamp(radialLen / 0.90, 0.0, 1.0);
        }
    }
    vec3 growthOffset = rootNormal * heightWeight;
    if (nearBlade && material.waterSurface.z > 0.0) {
        // Organic botanical tuft fanning: blades splay naturally in varied directions with only a subtle breeze bias.
        const vec2 subtleBreeze = vec2(0.82, 0.57);
        vec2 direction = growthNoise(root.xz * material.waterFlow.x) * 0.62 +
            right.xz * 0.46 + subtleBreeze * 0.18;
        direction = dot(direction, direction) > 0.000001 ? normalize(direction) : right.xz;
        if (clumpRadialWeight > 0.0) {
            direction = normalize(mix(direction, clumpRadialDir, 0.36 * clumpRadialWeight) + vec2(1e-5, 0.0));
        }
        vec3 tangentX = normalize(vec3(rootNormal.y, -rootNormal.x, 0.0));
        vec3 tangentZ = cross(tangentX, rootNormal);
        vec3 tiltDirection = direction.x * tangentX + direction.y * tangentZ;
        float tilt = mix(material.waterSurface.y, material.waterSurface.z, inMotion.y);
        float leanWeight = mix(heightWeight, bendWeight, 0.74);
        growthOffset = rootNormal * (cos(tilt) * heightWeight)
            + tiltDirection * (sin(tilt) * leanWeight);
    }
    vec3 localPosition = root + growthOffset * bladeHeight + widthAxis * (width * 0.5 * side);
    bool petal = terrainDetail && inMotion.y == 1.0;
    bool stem = terrainDetail && inMotion.y == 4.0;
    if (petal || stem) {
        float diameter = min(width, bladeHeight * 0.45);
        float stemHeight = bladeHeight - diameter * 0.5;
        vec3 tangent = normalize(right - rootNormal * dot(right, rootNormal));
        float along = petal ? stemHeight + diameter * (heightWeight - 0.5) : stemHeight * heightWeight;
        localPosition = root + rootNormal * along + tangent * (side * diameter * (petal ? 0.5 : 0.0325));
        if (petal) bendWeight = 1.0;
    }

    // 2D 滚动风浪与高频局部颤动叠加，根部固定，叶尖随阵风顺风压伏并微弯。
    float windGust = meadowWindGust(root.xz, ubo.time.w);
    float broadWave = sin(root.x * 0.115 + root.z * 0.073 - ubo.time.w * 1.28);
    float detailWave = sin(root.x * -0.31 + root.z * 0.27 - ubo.time.w * 2.15 +
                           inMotion.z * 6.2831853);
    const vec2 windDir = vec2(0.82, 0.57);
    const vec2 windCross = vec2(-0.57, 0.82);
    float gustPush = (0.04 + windGust * 0.30) + broadWave * 0.045;
    float flutter = detailWave * (0.018 + windGust * 0.022);
    vec2 windOffset = windDir * (gustPush + flutter) + windCross * (detailWave * 0.016);
    float windScale = terrainDetail ? 0.45 : (billboard ? 0.65 : 1.0);
    localPosition.xz += windOffset * (bladeHeight * bendWeight * windScale);
    localPosition.y -= windGust * windGust * 0.09 * bladeHeight * bendWeight * windScale;

    // 玩家与草根都在归一化场景空间。把原始场景的踩踏半径换到同一空间再比较。
    vec2 playerDeltaScene = rootScene.xz - ubo.playerPosition.xz;
    float playerDistanceScene = length(playerDeltaScene);
    float interaction = ubo.playerPosition.w * (
        1.0 - smoothstep(sceneScale * 0.55, sceneScale * 1.25, playerDistanceScene)
    );
    vec2 radialDirection = playerDistanceScene > sceneScale * 0.02
        ? playerDeltaScene / playerDistanceScene
        : vec2(0.0);
    vec2 movementDirection = length(ubo.playerVelocity.xz) > 0.08
        ? normalize(ubo.playerVelocity.xz)
        : radialDirection;
    // 结合远离脚步的径向和角色移动方向，使静止时草向外倒、移动时沿脚步方向弯折。
    vec2 trampleDirection = normalize(
        radialDirection * 0.58 + movementDirection * 0.72 + vec2(0.0001)
    );
    float trampleStrength = mix(1.0, 0.24, shortGrass);
    if (vegetation) trampleStrength *= min(1.0, bladeHeight / 0.35);
    localPosition.xz += trampleDirection * interaction * bendWeight * (nearBlade ? 0.30 : 0.18) * trampleStrength;
    localPosition.y -= interaction * bendWeight * 0.14 * trampleStrength;

    if (!billboard && !terrainDetail) localPosition.y -= (1.0 - fadeOut) * bladeHeight * 0.52;
    fragWorldPosition = (model * vec4(localPosition, 1.0)).xyz;
    gl_Position = ubo.projection * ubo.view * vec4(fragWorldPosition, 1.0);

    mat3 normalMatrix = transpose(localFromScene);
    fragBladeUv = vec2(side * 0.5 + 0.5, heightWeight);
    if (nearBlade) {
        // Combine terrain normal with radial clump dome and curved blade normal so every clump
        // and blade exhibits distinct sunlit vs shaded hemispheres while keeping hillside continuity.
        vec3 clumpNormal = normalize(rootNormal +
            vec3(clumpRadialDir.x, 0.0, clumpRadialDir.y) * (0.44 * clumpRadialWeight));
        vec3 bladeCurveNormal = normalize(rootNormal * (1.0 - 0.35 * heightWeight) +
            forward * (0.28 + 0.30 * heightWeight) + widthAxis * (side * 0.14));
        fragNormal = normalize(normalMatrix *
            normalize(rootNormal * 0.48 + clumpNormal * 0.32 + bladeCurveNormal * 0.20));
    } else {
        fragNormal = normalize(normalMatrix * mix(forward, rootNormal, vegetation ? 0.86 : 0.68));
    }
    fragLod = lod;
    fragVariation = inMotion.w;
    fragMapColor = inMapColor;
    fragCanopyBlend = terrainDetail ? inMotion.y : canopyBlend;
    fragWindGust = nearBlade ? windGust * mix(0.25, 1.0, tallBladeMask) : windGust;
    fragClumpTint = clumpTint;
}
