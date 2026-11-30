// name: Cyanotype
// A deep Prussian blue print with warm paper highlights.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    float exposure = smoothstep(0.06, 0.93, luma(original));
    vec3 blue = mix(vec3(0.018, 0.044, 0.12), vec3(0.065, 0.36, 0.57),
                    smoothstep(0.0, 0.65, exposure));
    vec3 printColor = mix(blue, vec3(0.98, 0.95, 0.83), smoothstep(0.2, 1.0, exposure));
    vec2 pixel = uv * uResolution;
    float paper = 0.035 * (noise(pixel * 0.25 + uSeed) - 0.5)
                + 0.025 * (hash(floor(pixel)) - 0.5);
    return mix(original, clamp(printColor + paper, 0.0, 1.0), uAmount);
}
