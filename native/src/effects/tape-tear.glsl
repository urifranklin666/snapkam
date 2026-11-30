// name: Tape Tear
// A worn video tape: wobbling rows, a tear that rolls by, colour bleed and grain.
vec3 effect(vec2 uv) {
    float t = uTime;
    float wobble = (noise(vec2(uv.y * 8.0, t * 3.0)) - 0.5) * 0.02 * uAmount;
    float tear = 1.0 - smoothstep(0.0, 0.02, abs(uv.y - fract(t * 0.23 + uSeed)));
    vec2 p = uv + vec2(wobble + tear * 0.12 * uAmount, 0.0);
    vec3 c = vec3(pic(p + vec2(0.004, 0.0)).r, pic(p).g, pic(p - vec2(0.006, 0.0)).b);
    c *= 0.88 + 0.12 * sin(uv.y * uResolution.y * 1.6);
    c += (hash(uv * uResolution + t) - 0.5) * 0.12 * uAmount;
    return mix(c, vec3(luma(c)) * vec3(1.05, 0.95, 1.15), 0.25);
}
