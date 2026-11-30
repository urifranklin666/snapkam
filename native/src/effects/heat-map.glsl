// name: Heat Map
// Brightness becomes a rolling band of colours.
vec3 palette(float t) {
    return 0.5 + 0.5 * cos(6.2831853 * (vec3(1.0, 0.9, 0.7) * t + vec3(0.0, 0.33, 0.67) + uSeed * 0.37));
}
vec3 effect(vec2 uv) {
    float l = luma(pic(uv));
    return palette(l * mix(1.0, 3.5, uAmount) + uTime * 0.15);
}
