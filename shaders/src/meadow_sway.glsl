vec2 windAt(vec2 at) {
    float gust = smoothstep(0.42, 0.86, noise2(at * 0.085 - ubo.time.w * vec2(0.62, 0.24)));
    return vec2(0.86, 0.34) * (0.10 + gust * 0.62);
}

vec2 leaning(vec3 root, float height) {
    vec2 sway = windAt(root.xz) + vec2(sin(ubo.time.w * 0.9 + root.x), cos(ubo.time.w * 0.7 + root.z)) * 0.06;
    return sway * height * height * 0.0046;
}
