#ifndef VULKCORE_SKY_ATMOSPHERE_GLSL
#define VULKCORE_SKY_ATMOSPHERE_GLSL

const float planetRadius = 6360000.0;
const float atmosphereHeight = 80000.0;
const vec2 skyScaleHeights = vec2(8000.0, 1200.0);
const vec3 rayleighScattering = vec3(5.8, 13.5, 33.1) * 1e-6;
const float mieScattering = 4.0e-6;
const float mieExtinction = 4.8e-6;

vec3 skyOpticalDepth(vec2 column) {
    return rayleighScattering * column.x + mieExtinction * column.y;
}

// Rationalized forms avoid subtracting nearly equal planet-scale radii.
float atmosphereBoundary(float height, float viewZenithCosine) {
    float radialDirection = (planetRadius + height) * viewZenithCosine;
    float shell = (atmosphereHeight - height) * (2.0 * planetRadius + atmosphereHeight + height);
    float root = sqrt(max(radialDirection * radialDirection + shell, 0.0));
    return radialDirection > 0.0 ? shell / (root + radialDirection) : root - radialDirection;
}

// Approximate the solar column for an exponential atmosphere, with a finite
// tangent path at the horizon. A ray that intersects the planet is in shadow.
vec3 skySunTransmission(float height, float sunZenithCosine) {
    float radius = planetRadius + height;
    vec2 density = exp(-height / skyScaleHeights);
    if (sunZenithCosine >= 0.0) {
        const float pi = 3.14159265359;
        vec2 curvature = 8.0 * skyScaleHeights / (pi * radius);
        vec2 effectiveCosine = 0.5 * (sunZenithCosine +
            sqrt(vec2(sunZenithCosine * sunZenithCosine) + curvature));
        return exp(-skyOpticalDepth(density * skyScaleHeights / effectiveCosine));
    }

    float tangentRadiusFraction = sqrt(max(1.0 - sunZenithCosine * sunZenithCosine, 0.0));
    float tangentHeight = height - radius * sunZenithCosine * sunZenithCosine / (1.0 + tangentRadiusFraction);
    if (tangentHeight < 0.0) return vec3(0.0);
    float tangentRadius = planetRadius + tangentHeight;
    vec2 tangentWidth = sqrt(2.0 * tangentRadius * skyScaleHeights);
    vec2 x = (-radius * sunZenithCosine) / tangentWidth;
    // Extending the integral past the tangent adds a bounded Gaussian column.
    vec2 extraColumn = 1.0 - exp(-1.128379 * x - 0.5 * x * x);
    vec2 column = exp(-tangentHeight / skyScaleHeights) * (0.886227 * tangentWidth) * (1.0 + extraColumn);
    return exp(-skyOpticalDepth(column));
}

AtmosphereSample integrateSkyAtmosphere(float cameraHeight, vec3 ray, vec3 sun, vec3 sunlight, int sampleCount) {
    float height = clamp(cameraHeight, 1.0, atmosphereHeight);
    float radius = planetRadius + height;
    float viewRadialSpeed = radius * ray.y;
    float distance = atmosphereBoundary(height, ray.y);

    float groundShell = height * (2.0 * planetRadius + height);
    float groundDiscriminant = viewRadialSpeed * viewRadialSpeed - groundShell;
    bool hitsGround = ray.y < 0.0 && groundDiscriminant >= 0.0;
    if (hitsGround) distance = groundShell / (-viewRadialSpeed + sqrt(groundDiscriminant));

    vec2 viewColumn = vec2(0.0);
    vec3 rayleighLight = vec3(0.0);
    vec3 mieLight = vec3(0.0);
    float raySunCosine = clamp(dot(ray, sun), -1.0, 1.0);
    for (int i = 0; i < sampleCount; ++i) {
        // Quadratic spacing resolves the dense air closest to the camera.
        float start = float(i) / float(sampleCount);
        float end = float(i + 1) / float(sampleCount);
        float stepDistance = distance * (end * end - start * start);
        float t = distance * (end * end + start * start) * 0.5;
        float radialOffset = t * (2.0 * viewRadialSpeed + t);
        float sampleRadius = sqrt(radius * radius + radialOffset);
        float sampleHeight = max(height + radialOffset / (sampleRadius + radius), 0.0);
        vec2 stepColumn = exp(-sampleHeight / skyScaleHeights) * stepDistance;
        float localSunCosine = (radius * sun.y + t * raySunCosine) / sampleRadius;
        vec3 transmission = exp(-skyOpticalDepth(viewColumn + 0.5 * stepColumn)) *
            skySunTransmission(sampleHeight, localSunCosine);
        rayleighLight += stepColumn.x * transmission;
        mieLight += stepColumn.y * transmission;
        viewColumn += stepColumn;
    }

    const float inverseFourPi = 0.07957747;
    const float anisotropy = 0.78;
    const float miePeak = (1.0 + anisotropy) / ((1.0 - anisotropy) * (1.0 - anisotropy));
    vec3 radiance = rayleighLight * rayleighScattering * rayleighPhase(raySunCosine) +
        mieLight * mieScattering * miePeak * miePhase(raySunCosine, anisotropy);
    vec3 transmittance = exp(-skyOpticalDepth(viewColumn));
    if (hitsGround) {
        float groundSunCosine = (radius * sun.y + distance * raySunCosine) / planetRadius;
        radiance += vec3(0.065) * max(groundSunCosine, 0.0) * transmittance *
            skySunTransmission(0.0, groundSunCosine);
    }
    // Convert the scene's relative sunlight intensity to the sky's radiance scale.
    const float skyExposure = 6.0;
    return AtmosphereSample(transmittance, radiance * sunlight * (skyExposure * inverseFourPi));
}

AtmosphereSample integrateSkyAtmosphere(float cameraHeight, vec3 ray, vec3 sun, vec3 sunlight) {
    return integrateSkyAtmosphere(cameraHeight, ray, sun, sunlight, 16);
}

#endif
