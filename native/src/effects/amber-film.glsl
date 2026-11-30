// name: Amber Film
// Warm highlights, lifted blacks, fine grain, and a soft vignette.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    float brightness = luma(original);
    vec3 film = mix(vec3(brightness), original, 0.75);
    film = film * vec3(1.07, 0.98, 0.84) + vec3(0.045, 0.033, 0.024);
    vec2 center = 2.0 * uv - 1.0;
    film *= 1.0 - 0.32 * smoothstep(0.22, 1.65, dot(center, center));
    vec2 grainFrame = vec2(floor(uTime * 24.0), uSeed);
    float grain = hash(floor(uv * uResolution) + grainFrame * vec2(17.0, 23.0)) - 0.5;
    film += grain * mix(0.11, 0.035, brightness);
    return mix(original, clamp(film, 0.0, 1.0), uAmount);
}
