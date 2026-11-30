// name: Night Vision
// Lifted shadows, green phosphor, and rolling scanlines.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    vec2 pixel = uv * uResolution;
    float brightness = sqrt(luma(original));
    float grain = hash(floor(pixel) + vec2(uSeed, floor(uTime * 30.0) * 13.0)) - 0.5;
    float pitch = max(3.0, uResolution.y / 180.0);
    float scanline = 0.92 + 0.08 * cos(6.2831853 * pixel.y / pitch);
    float sweep = fract(uv.y - uTime * 0.24);
    float glow = 0.10 * (1.0 - smoothstep(0.0, 0.15, min(sweep, 1.0 - sweep)));
    vec2 center = 2.0 * uv - 1.0;
    float vignette = 1.0 - 0.65 * smoothstep(0.22, 1.65, dot(center, center));
    float signal = clamp((brightness + 0.14 * grain + glow) * scanline * vignette, 0.0, 1.0);
    vec3 phosphor = mix(vec3(0.018, 0.069, 0.035), vec3(0.58, 1.0, 0.66), signal);
    return mix(original, phosphor, uAmount);
}
