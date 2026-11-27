// Fragment-side surface decode shared by gbuffer.frag and forward_lit.frag (included after lit_common.glsl).
layout(set = 1, binding = 0) uniform sampler2D tex;

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inWorld;
layout(location = 3) in vec3 inNormal;
layout(location = 4) in vec4 inCur;
layout(location = 5) in vec4 inPrev;

struct Surface {
    vec3 albedo; // linear
    float alpha;
    vec3 n;      // world normal facing the viewer for double-sided materials
    bool lit;
};

Surface surface(DrawInfo d) {
    Surface s;
    vec4 t = texture(tex, inUv, lit.fogRange.w);
    s.alpha = t.a * inColor.a;
    if (s.alpha < pc.params.x) discard;
    s.lit = d.material.w > 0.5 && dot(inNormal, inNormal) > 1e-12;
    // The 1998 vertex colour / prelight is gamma-space shading: mixed in by bakedLightMix on lit surfaces, fully on unlit ones.
    vec3 baked = mix(vec3(1.0), inColor.rgb, s.lit ? lit.sky.w : 1.0);
    s.albedo = srgbToLinear(min(t.rgb * baked * pc.params.y, vec3(1.0)));
    s.n = vec3(0.0);
    if (s.lit) {
        s.n = normalize(inNormal);
        if (d.misc.y != 0u && dot(s.n, lit.eye.xyz - inWorld) < 0.0) s.n = -s.n;
    }
    return s;
}
