// name: Solarize
// Bright tones fold back toward shadow, with a copper highlight band.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    float tone = luma(original);
    float pivot = 0.52 + 0.16 * (hash(vec2(uSeed, 9.0)) - 0.5);
    float rising = tone / pivot;
    float falling = 1.0 - 0.70 * (tone - pivot) / (1.0 - pivot);
    float exposure = min(rising, falling);
    vec3 silver = mix(vec3(0.026, 0.049, 0.094), vec3(0.99, 0.93, 0.82), exposure);
    float copper = smoothstep(pivot - 0.12, pivot + 0.15, tone);
    vec3 color = silver * mix(vec3(0.83, 0.95, 1.06), vec3(1.0, 0.62, 0.42), copper);
    return mix(original, clamp(color, 0.0, 1.0), uAmount);
}
