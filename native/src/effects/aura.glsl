// name: Aura
// Outlines peel off and float outward as rings of changing colour.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    vec2 px = 2.0 / uResolution;
    float a = luma(pic(uv - vec2(px.x, 0.0))), b = luma(pic(uv + vec2(px.x, 0.0)));
    float c = luma(pic(uv - vec2(0.0, px.y))), d = luma(pic(uv + vec2(0.0, px.y)));
    float edge = smoothstep(0.08, 0.3, length(vec2(b - a, d - c)) * 3.0);
    vec3 line_ = hueShift(vec3(1.0, 0.25, 0.1), uTime * 0.2 + uSeed * 0.1) * edge;
    // What was drawn before, a little larger each frame; only the part brighter than the picture is the glow.
    vec2 out_ = 0.5 + (uv - 0.5) * (1.0 - 0.012 - 0.02 * uAmount);
    vec3 glow = max(prev(out_) - pic(out_), 0.0);
    glow = hueShift(glow, 0.035) * mix(0.0, 0.95, smoothstep(0.0, 0.4, uAmount));
    return now + max(glow, line_ * uAmount);
}
