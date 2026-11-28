// The analytic environment of the lit pipeline (Lighting::skyColor / horizonColor / groundColor), shared by the lit
// shaders and the ray tracing passes: the visible sky, the ambient light and what GI ray misses and reflections see.

// Radiance along d: the zenith colour falls to the horizon colour with (1 - d.y)^2 (the CIE sky gradation: a clear
// sky brightens towards the horizon, an overcast one towards the zenith); below the horizon lies the ground.
vec3 skyRadiance(vec3 d, vec3 zenith, vec3 horizon, vec3 ground) {
    float w = 1.0 - max(d.y, 0.0);
    return mix(mix(zenith, horizon, w * w), ground, smoothstep(0.0, 0.04, -d.y));
}

// Its cosine-weighted mean over the hemisphere around n (irradiance / pi). The ground fills (1 - n.y) / 2 of that
// hemisphere; the horizon's share of the sky part is fitted to the exact integrals for n straight up (1/6),
// horizontal (0.401) and straight down (1).
vec3 skyAmbient(vec3 n, vec3 zenith, vec3 horizon, vec3 ground) {
    float t = 1.0 - n.y;
    return mix(ground, mix(zenith, horizon, 0.1667 + (0.0523 + 0.182 * t) * t), 0.5 + 0.5 * n.y);
}
