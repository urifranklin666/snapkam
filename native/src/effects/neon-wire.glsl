// name: Neon Wire
// Edges glow in moving colours over a darkened picture.
vec3 effect(vec2 uv) {
    vec2 px = 1.5 / uResolution;
    float a = luma(pic(uv - vec2(px.x, 0.0))), b = luma(pic(uv + vec2(px.x, 0.0)));
    float c = luma(pic(uv - vec2(0.0, px.y))), d = luma(pic(uv + vec2(0.0, px.y)));
    float edge = smoothstep(0.03, 0.25, length(vec2(b - a, d - c)) * 3.0);
    vec3 base = floor(pic(uv) * 4.0) / 4.0 * mix(0.6, 0.15, uAmount);
    vec3 glow = hueShift(vec3(1.0, 0.1, 0.6), uv.y * 0.6 + uTime * 0.15 + uSeed * 0.1);
    return mix(base, glow, edge * (0.5 + 0.5 * uAmount)) + glow * edge * uAmount * 0.6;
}
