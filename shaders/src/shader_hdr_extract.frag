#version 450

// Bloom 亮区提取。保留线性 RGB 中超过阈值的颜色和亮度，供后续多级滤波。

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(binding = 0) uniform sampler2D source;
layout(push_constant) uniform Parameters { vec4 value; } parameters;

void main() {
    vec3 color = max(texture(source, uv).rgb, vec3(0.0));
    color = min(color, vec3(12.0));
    float lum = dot(color, vec3(0.2126, 0.7152, 0.0722));
    float threshold = parameters.value.x;
    float smoothing = parameters.value.y;
    // Soft-Knee Excess：仅平滑提取超过阈值的柔光能量，避免阈值处带入整片基色。
    float knee = max(smoothing, 1e-4);
    float soft = clamp(lum - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / (4.0 * knee);
    float contribution = max(lum - threshold, soft) / max(lum, 1e-4);
    outColor = vec4(color * contribution, 1.0);
}
