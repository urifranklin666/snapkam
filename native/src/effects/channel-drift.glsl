// name: Channel Drift
// The three colours slide apart, and bands of the picture jump sideways.
vec3 effect(vec2 uv) {
    float t = uTime;
    float bands = mix(6.0, 40.0, hash(vec2(floor(t * 7.0), uSeed)));
    float band = floor(uv.y * bands);
    float burst = step(0.72, hash(vec2(band, floor(t * 9.0) + uSeed)));
    float shove = (hash(vec2(band, floor(t * 13.0))) - 0.5) * 0.18 * uAmount * burst;
    vec2 p = uv + vec2(shove, 0.0);
    float d = 0.004 + 0.03 * uAmount * (0.5 + 0.5 * sin(t * 1.7 + uSeed));
    vec3 c = vec3(pic(p + vec2(d, 0.0)).r, pic(p).g, pic(p - vec2(d, d * 0.4)).b);
    return mix(c, hueShift(c, t * 0.07 + band * 0.05), 0.35 * uAmount + 0.4 * burst);
}
