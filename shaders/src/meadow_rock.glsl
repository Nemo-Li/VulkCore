// Project the meadow brush and relief onto arbitrary rocks, including tiled
// terrain. Pass gradients explicitly so partial rock coverage keeps valid mips.
struct StoneProjection {
    vec3 world;
    vec3 dx;
    vec3 dy;
    vec3 weights;
};

vec3 rockTexture(sampler2D tex, vec2 uv, vec2 dx, vec2 dy) {
#ifdef MEADOW_MESH_ROCK
    return texture(tex, vec2(uv.x, 1.0 - uv.y)).rgb;
#else
    const vec2 flip = vec2(1.0, -1.0);
    return textureGrad(tex, vec2(uv.x, 1.0 - uv.y), dx * flip, dy * flip).rgb;
#endif
}

// Project the brushwork on all three planes. Red and blue hold the two stroke sizes.
vec2 brushStrokes(StoneProjection p) {
    const float scale = 0.33;
    return rockTexture(strokes, p.world.zy * scale, p.dx.zy * scale, p.dy.zy * scale).rb * p.weights.x
         + rockTexture(strokes, p.world.xz * scale, p.dx.xz * scale, p.dy.xz * scale).rb * p.weights.y
         + rockTexture(strokes, p.world.xy * scale + 0.37, p.dx.xy * scale, p.dy.xy * scale).rb * p.weights.z;
}

// Reorient each plane's local slope into world coordinates. The fourth
// component carries ridge and crevice detail at the same spatial frequency.
vec4 relief(StoneProjection p, float scale, vec2 shiftX, vec2 shiftY, vec2 shiftZ) {
    vec3 x = rockTexture(rockFace, p.world.zy * scale + shiftX, p.dx.zy * scale, p.dy.zy * scale) - 0.5;
    vec3 y = rockTexture(rockFace, p.world.xz * scale + shiftY, p.dx.xz * scale, p.dy.xz * scale) - 0.5;
    vec3 z = rockTexture(rockFace, p.world.xy * scale + shiftZ, p.dx.xy * scale, p.dy.xy * scale) - 0.5;
    return vec4(0.0, x.y, x.x, x.z) * p.weights.x
         + vec4(y.x, 0.0, y.y, y.z) * p.weights.y
         + vec4(z.x, z.y, 0.0, z.z) * p.weights.z;
}

float rockStrata(vec3 world, float layer, float strength) {
    float row = floor(layer);
    float dark = (fract(layer) - 0.5) / 0.07;
    float pale = (fract(layer) - 0.33) / 0.08;
    float broken = fieldNoise(vec2(world.x + world.z, world.z - world.x) * 0.8 + row * 3.0);
    float amount = smoothstep(0.50, 0.68, hash1(vec2(row, 5.0)) * 0.55 + broken * 0.55) * strength;
    return (1.0 - 0.24 * amount * exp(-dark * dark)) * (1.0 + 0.16 * amount * exp(-pale * pale));
}
