// Shared by the butterfly mesh and the sparkles left behind it.
#include "field_bloom.glsl"

layout(location = 7) in vec4 aHome;      // terrain sample (tiled) or local home, seed
layout(location = 8) in vec4 aWay;       // radius, period, signed wing size, palette
layout(location = 9) in vec4 aSeat;      // flower root
layout(location = 10) in vec4 aSeatForm; // flower shape

const float fullTurn = 6.2832;

float fadeNearEye(vec3 point) {
    float d = distance(fieldEye(), point);
    return smoothstep(0.7, 1.9, d) * (paintedTerrain() ? descending(36.0, 23.0, d) : 1.0);
}

vec2 rotatePath(vec2 p) {
    float angle = aHome.w * 18.8496;
    float c = cos(angle), s = sin(angle);
    return vec2(p.x * c - p.y * s, p.x * s + p.y * c);
}

vec2 pathOffset(float angle) {
    float phase = aHome.w * fullTurn;
    float x = cos(angle) + 0.16 * cos(2.0 * angle + phase) + 0.05 * cos(3.0 * angle + 2.0 * phase);
    float z = 0.84 * sin(angle) + 0.16 * sin(2.0 * angle + phase * 1.7)
           + 0.05 * sin(3.0 * angle + phase * 0.6);
    return rotatePath(vec2(x * sign(aWay.z), z)) * aWay.x;
}

// Tangent of pathOffset before applying the radius.
vec2 pathHeading(float angle) {
    float phase = aHome.w * fullTurn;
    float x = -sin(angle) - 0.32 * sin(2.0 * angle + phase) - 0.15 * sin(3.0 * angle + 2.0 * phase);
    float z = 0.84 * cos(angle) + 0.32 * cos(2.0 * angle + phase * 1.7)
           + 0.15 * cos(3.0 * angle + phase * 0.6);
    return normalize(rotatePath(vec2(x * sign(aWay.z), z)));
}

struct Flight {
    vec3 center;
    vec3 forward;
    vec3 up;
    float beat;
    float glide;
    float perched;
};

Flight butterflyAt(float time) {
    float seed = aHome.w;
    float phase = seed * fullTurn;
    float period = aWay.y;
    // Rest for a third of the lap. Quintic easing and its derivative give
    // a smooth takeoff and landing with zero speed at both ends.
    const float rest = 0.34;
    float lap = fract(time / period + seed * 3.7);
    float t = clamp((lap - rest) / (1.0 - rest), 0.0, 1.0);
    float angle = fullTurn * t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
    float speed = fullTurn * 30.0 * t * t * (1.0 - t) * (1.0 - t) / ((1.0 - rest) * period);
    float perched = 1.0 - smoothstep(0.02, 0.30, speed * aWay.x);

    // Follow the swaying flower head only while perched.
    vec3 base, cover;
    vec2 lean;
    float height;
    bool grows = stand(aSeat, aSeatForm, aHome.xyz, time, base, lean, height, cover);
    vec3 up = vec3(0.0, 1.0, 0.0);
    vec3 head = grows ? stemAt(base, lean, height, 1.0) : vec3(aSeat.x, 0.8, aSeat.y);
    vec3 face = grows ? faceAt(aSeat, aSeatForm, lean) : up;
    head.xz = mix(aSeat.xy, head.xz, perched);
    up = normalize(mix(up, face, perched * 0.75));

    vec2 offset = pathOffset(angle) - pathOffset(0.0);
    float rise = (1.0 - cos(angle)) * (0.24 + 0.08 * sin(2.0 * angle + phase));
    vec3 center = head + face * (0.012 + 0.10 * abs(aWay.z)) + vec3(offset.x, rise, offset.y);
    float climb = sin(angle) * 0.24 * speed;

    // Steer away from the walker and resume beating the wings.
    vec2 separation = center.xz - walker().xz;
    float distanceToWalker = length(separation);
    float startled = descending(2.0, 0.4, distanceToWalker);
    if (paintedTerrain()) startled *= ubo.playerPosition.w;
    center.xz += separation / max(distanceToWalker, 0.08) * 1.1 * startled;
    center.y += 0.25 * startled;
    perched *= 1.0 - smoothstep(0.0, 0.25, startled);

    float beat = time * fullTurn * (3.5 + 1.3 * fract(seed * 5.1)) + 0.8 * sin(time * 0.7 + phase);
    float glideCycle = sin(time * (0.75 + 0.5 * fract(seed * 9.7)) + phase * 3.0);
    float glide = smoothstep(0.62, 0.90, glideCycle) * (1.0 - startled);
    float flapping = (1.0 - glide) * (1.0 - perched);
    vec2 heading = pathHeading(angle);
    vec2 side = vec2(-heading.y, heading.x);
    center.y += (-0.042 * sin(beat - 0.3) + 0.055 * sin(time * 3.1 + phase * 2.0)
              + 0.030 * sin(time * 5.3 + phase)) * flapping;
    center.xz += side * (0.060 * sin(time * 2.7 + phase)
               + 0.030 * sin(time * 4.9 + phase * 3.0)) * flapping;

    // Follow the slope in flight. Keep the exact flower position at rest.
    if (paintedTerrain() && perched < 1.0)
        center.y += (driftHeight(center.xz) - driftHeight(aSeat.xy)) * (1.0 - perched);

    // Bank into turns, then orthogonalize the body axes.
    vec2 before = pathHeading(angle - 0.12);
    vec2 after = pathHeading(angle + 0.12);
    float bend = (before.x * after.y - before.y * after.x) / 0.24 * speed;
    up = normalize(up + vec3(side.x, 0.0, side.y) * clamp(bend * 0.42, -0.75, 0.75) * (1.0 - perched));
    float pitch = clamp(climb * 0.45, -0.5, 0.5) * (1.0 - perched) + 0.30 * flapping;
    vec3 forward = normalize(vec3(heading.x, pitch, heading.y));
    forward = normalize(forward - up * dot(forward, up) * mix(0.35, 1.0, perched));
    up = normalize(up - forward * dot(forward, up));
    return Flight(center, forward, up, beat, glide, perched);
}
