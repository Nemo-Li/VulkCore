void flowerColors(float kind, float hue, out vec3 vFoot, out vec3 vTip, out vec3 vHeart) {
    if (kind < 0.5) {
        vFoot = vec3(0.86, 0.94, 0.72);
        vTip = mix(vec3(1.15, 1.15, 1.10), vec3(1.15, 1.09, 0.99), hue);
        vHeart = vec3(1.25, 0.66, 0.03);
    } else if (kind < 1.5) {
        vFoot = vec3(1.15, 0.66, 0.02);
        vTip = mix(vec3(1.12, 0.84, 0.07), vec3(1.12, 0.94, 0.24), hue);
        vHeart = vec3(1.05, 0.58, 0.02);
    } else if (kind < 2.5) {
        vFoot = vec3(0.72, 0.90, 1.08);
        vTip = mix(vec3(0.15, 0.46, 1.08), vec3(0.28, 0.64, 1.12), hue);
        vHeart = vec3(1.20, 0.90, 0.16);
    } else if (kind < 3.5) {
        vFoot = mix(vec3(1.10, 0.84, 0.26), vec3(1.10, 0.66, 0.17), hue);
        vTip = mix(vec3(1.12, 1.02, 0.70), vec3(1.12, 0.88, 0.46), hue);
        vHeart = vec3(1.02, 0.56, 0.06);
    } else {
        vFoot = vec3(0.90, 0.07, 0.015);
        vTip = mix(vec3(1.25, 0.28, 0.03), vec3(1.25, 0.46, 0.06), hue);
        vHeart = vTip;
    }
}
